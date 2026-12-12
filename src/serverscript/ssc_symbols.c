/*
 * Symbol tables for the compiler.
 *
 * Names come from the same two sources the reference compiler uses:
 *
 *   .pack       one `id=name` per line, one file per namespace (npc.pack,
 *               obj.pack, interface.pack, ...)
 *   .constant   one `^name value` per line, scattered through the content tree
 *
 * A constant keeps its literal text rather than a parsed number, because a
 * constant can expand to anything the grammar accepts — a string, a coord, a
 * symbol name — not just an integer.
 */

#include "ssc.h"
#include "rscache_nameids.h"
#include "ss_dbcolumn.h"
#include "ssc_hash.h"
#include <assert.h>

#include "content/content_register.h"
#include "content/content_value.h"
#include "mem/torirs_mem.h"

#include <sys/stat.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A revision's own folder (it holds `.revision`): that revision's scripts,
 * compiled only when its pack names them (`--sources`), never by a walk of
 * the tree around it (docs/PACK_REVCONFIG.md, "Nothing inherits"). Here, not
 * in ssc_build.c: the symbol and compile walks ask it too, and a test that
 * links the compiler without the build driver must still link. */
int
ssc_revision_dir(const char* path)
{
    return ContentRegister_IsRevisionDir(path);
}

static FILE*
symbols_fopen(
    const struct SSC_Symbols* symbols,
    const char* path);
static DIR*
symbols_opendir(
    const struct SSC_Symbols* symbols,
    const char* dir);

/* ------------------------------------------------------------------ */

void
SSC_SymbolsInit(struct SSC_Symbols* symbols)
{
    memset(symbols, 0, sizeof(*symbols));
}

void
SSC_SymbolsFree(struct SSC_Symbols* symbols)
{
    int i;

    if( !symbols )
        return;

    for( i = 0; i < symbols->count; i++ )
    {
        ToriMem_Free(ToriMem_Compiler(), symbols->entries[i].text);
        ToriMem_Free(ToriMem_Compiler(), symbols->entries[i].origin);
        ToriMem_Free(ToriMem_Compiler(), symbols->entries[i].file);
    }
    ToriMem_Free(ToriMem_Compiler(), symbols->entries);
    ToriMem_Free(ToriMem_Compiler(), symbols->order);
    ToriMem_Free(ToriMem_Compiler(), symbols->name_slots);
    ToriMem_Free(ToriMem_Compiler(), symbols->name_next);
    ToriMem_Free(ToriMem_Compiler(), symbols->carriers);
    ToriMem_Free(ToriMem_Compiler(), symbols->varbit_widths);
    ToriMem_Free(ToriMem_Compiler(), symbols->varbit_widths_server);
    ToriMem_Free(ToriMem_Compiler(), symbols->exempt);
    ToriMem_Free(ToriMem_Compiler(), symbols->read_exempt);
    memset(symbols, 0, sizeof(*symbols));
}

/*
 * The name index: every distinct name maps to the chain of entries that carry
 * it, in insertion order.
 *
 * The lookups used to binary-search a name-sorted permutation of `entries`,
 * and every load that interleaves adds with lookups (a dbtable file resolving
 * its table before adding its columns, the builtins checking for a pack name
 * before seeding one, a constant checking for its own duplicate) re-sorted all
 * ~250,000 names for the next lookup. That was two thirds of a full compile:
 * 11 of 17 seconds on the 2026-10-09 tree, before a single script was read.
 * A hash insert keeps the index current for free, so nothing is ever re-sorted
 * on the lookup path.
 */
static uint32_t
name_hash(const char* name)
{
    uint32_t hash = 2166136261u;

    for( ; *name; name++ )
        hash = (hash ^ (uint8_t)*name) * 16777619u;
    return hash;
}

/** The slot holding `name`'s chain, or the empty slot where it would go. */
static int
index_slot(const struct SSC_Symbols* symbols, const char* name)
{
    uint32_t mask = (uint32_t)symbols->name_slot_capacity - 1;
    uint32_t slot = name_hash(name) & mask;

    for( ;; )
    {
        int32_t head = symbols->name_slots[slot].head;

        if( head < 0 || strcmp(symbols->entries[head].name, name) == 0 )
            return (int)slot;
        slot = (slot + 1) & mask;
    }
}

static void index_insert(struct SSC_Symbols* symbols, int entry);

static void
index_rebuild(struct SSC_Symbols* symbols, int capacity)
{
    int count = symbols->count;

    ToriMem_Free(ToriMem_Compiler(), symbols->name_slots);
    symbols->name_slot_capacity = capacity;
    symbols->name_slots = (struct SSC_SymbolSlot*)ToriMem_Alloc(
        ToriMem_Compiler(), (size_t)capacity * sizeof(*symbols->name_slots));
    for( int i = 0; i < capacity; i++ )
    {
        symbols->name_slots[i].head = -1;
        symbols->name_slots[i].tail = -1;
    }
    symbols->name_slot_used = 0;
    /* Re-inserting in entry order is what keeps each chain in insertion order. */
    for( int i = 0; i < count; i++ )
        index_insert(symbols, i);
}

static void
index_insert(struct SSC_Symbols* symbols, int entry)
{
    int slot;

    if( symbols->name_next_capacity < symbols->capacity )
    {
        symbols->name_next = (int32_t*)ToriMem_Realloc(
            ToriMem_Compiler(), symbols->name_next, (size_t)symbols->capacity * sizeof(int32_t));
        symbols->name_next_capacity = symbols->capacity;
    }
    /* Half full at most, so a probe run stays short. */
    if( (symbols->name_slot_used + 1) * 2 > symbols->name_slot_capacity )
    {
        index_rebuild(symbols, symbols->name_slot_capacity ? symbols->name_slot_capacity * 2
                                                            : 4096);
        return;
    }
    symbols->name_next[entry] = -1;
    slot = index_slot(symbols, symbols->entries[entry].name);
    if( symbols->name_slots[slot].head < 0 )
    {
        symbols->name_slots[slot].head = entry;
        symbols->name_slot_used++;
    }
    else
    {
        symbols->name_next[symbols->name_slots[slot].tail] = entry;
    }
    symbols->name_slots[slot].tail = entry;
}

/** The first entry (in insertion order) named `name`, or -1. */
static int
index_first(const struct SSC_Symbols* symbols, const char* name)
{
    if( !symbols->name_slots )
        return -1;
    return symbols->name_slots[index_slot(symbols, name)].head;
}

int
SSC_SymbolsAdd(
    struct SSC_Symbols* symbols,
    const char* name,
    int32_t value,
    enum SSC_SymbolKind kind,
    const char* text)
{
    struct SSC_Symbol* entry;

    assert(name);
    if( !*name )
        return 0;

    if( symbols->count == symbols->capacity )
    {
        int capacity = symbols->capacity ? symbols->capacity * 2 : 1024;
        struct SSC_Symbol* grown = (struct SSC_Symbol*)ToriMem_Realloc(
            ToriMem_Compiler(), symbols->entries, (size_t)capacity * sizeof(*grown));

        symbols->entries = grown;
        symbols->capacity = capacity;
    }

    entry = &symbols->entries[symbols->count++];
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->value = value;
    entry->kind = kind;
    entry->text = text ? ToriMem_Strdup(ToriMem_Compiler(), text) : NULL;

    symbols->sorted = 0;
    index_insert(symbols, symbols->count - 1);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Lookup                                                              */
/* ------------------------------------------------------------------ */

static struct SSC_Symbols* g_sort_symbols;

static int
cmp_order(
    const void* a,
    const void* b)
{
    const struct SSC_Symbol* x = &g_sort_symbols->entries[*(const int32_t*)a];
    const struct SSC_Symbol* y = &g_sort_symbols->entries[*(const int32_t*)b];
    int order = strcmp(x->name, y->name);

    if( order )
        return order;
    /* Same name in two namespaces is normal (an interface and a loc can share
     * one); order by kind so a kind-qualified lookup can binary-search to the
     * right one. */
    if( x->kind != y->kind )
        return (int)x->kind - (int)y->kind;
    /* Insertion order last, so the sort is total and the report it feeds reads
     * the same on every machine. */
    return x < y ? -1 : (x > y);
}

static void
ensure_sorted(struct SSC_Symbols* symbols)
{
    int i;

    if( symbols->sorted || symbols->count == 0 )
        return;

    symbols->order = (int32_t*)ToriMem_Realloc(
        ToriMem_Compiler(), symbols->order, (size_t)symbols->count * sizeof(int32_t));
    for( i = 0; i < symbols->count; i++ )
        symbols->order[i] = i;

    g_sort_symbols = symbols;
    qsort(symbols->order, (size_t)symbols->count, sizeof(int32_t), cmp_order);
    g_sort_symbols = NULL;
    symbols->sorted = 1;
}

/**
 * The kinds that share one RuneScript `%name` domain, as `content.ini`'s
 * `vardomain` column declares them.
 *
 * Read from the register rather than listed here, for the reason §8.5 of
 * CONTENT_ARCHITECTURE.md gives about the allocator: a second copy of a
 * membership list is a list that silently stops agreeing. Defaults only — the
 * compiler is handed `--pack DIR` paths, not a tree root, so it has no
 * `content.ini` to overlay, exactly as `kind_for_pack` already assumes.
 */
static int
shared_var_kinds(unsigned char* out)
{
    static struct ContentRegister registry;
    static int loaded;
    int count = 0;

    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }
    for( int i = 0; i < registry.count; i++ )
    {
        enum SSC_SymbolKind kind;

        if( !registry.entries[i].shared_var_domain )
            continue;
        kind = SSC_SymbolKindForNamespace(registry.entries[i].name);
        if( kind == SSC_SYM_UNKNOWN )
            continue;
        out[kind] = 1;
        count++;
    }
    return count;
}

/** The namespace a kind is spelled with, for diagnostics. Never NULL. */
static const char*
kind_label(enum SSC_SymbolKind kind)
{
    return SSC_SymbolKindLabel(kind);
}

const char*
SSC_SymbolKindLabel(enum SSC_SymbolKind kind)
{
    static struct ContentRegister registry;
    static int loaded;

    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }
    for( int i = 0; i < registry.count; i++ )
    {
        if( SSC_SymbolKindForNamespace(registry.entries[i].name) == kind )
            return registry.entries[i].name;
    }
    /* The kinds the compiler seeds itself, which no content namespace names:
     * an ambiguity warning that said `? 118` for the `inv` TYPE seed sent a
     * reader looking for a content file that does not exist. */
    if( kind == SSC_SYM_TYPE )
        return "type";
    if( kind == SSC_SYM_CONSTANT )
        return "constant";
    if( kind == SSC_SYM_LOCSHAPE )
        return "locshape";
    if( kind == SSC_SYM_NPC_MODE )
        return "npc_mode";
    if( kind == SSC_SYM_UNKNOWN )
        return "unknown";
    return "?";
}

int
SSC_SymbolsValidate(struct SSC_Symbols* symbols)
{
    unsigned char in_domain[SSC_SYM_KIND_COUNT];
    int problems = 0;
    int domain_count;

    assert(symbols);
    if( symbols->count < 2 )
        return 0;
    memset(in_domain, 0, sizeof(in_domain));
    domain_count = shared_var_kinds(in_domain);

    /*
     * Rule 0 — an exemption has to exempt something.
     *
     * `wholewrite=allow` on a varp nothing is based on is an assertion that a
     * variable is shared when it is not, and it reads to the next person as
     * evidence the write was thought about. An escape hatch that can be left
     * behind after the thing it excused is gone stops meaning anything, so it is
     * checked the same way the rule it escapes is.
     */
    for( int i = 0; i < symbols->exempt_count; i++ )
    {
        if( SSC_SymbolsCarrier(symbols, symbols->exempt[i]) )
            continue;
        fprintf(stderr,
                "sscompile: varp %d declares `wholewrite=allow` but no varbit is based on "
                "it — there is nothing to exempt\n",
                symbols->exempt[i]);
        problems++;
    }
    for( int i = 0; i < symbols->read_exempt_count; i++ )
    {
        if( SSC_SymbolsCarrier(symbols, symbols->read_exempt[i]) )
            continue;
        fprintf(stderr,
                "sscompile: varp %d declares `wholeread=allow` but no varbit is based on "
                "it — there is nothing to exempt\n",
                symbols->read_exempt[i]);
        problems++;
    }

    ensure_sorted(symbols);
    if( !symbols->order )
        return 0;

    for( int i = 1; i < symbols->count; i++ )
    {
        const struct SSC_Symbol* previous = &symbols->entries[symbols->order[i - 1]];
        const struct SSC_Symbol* current = &symbols->entries[symbols->order[i]];

        if( strcmp(previous->name, current->name) != 0 )
            continue;

        /*
         * Rule 1 — a constant means one thing.
         *
         * Any second declaration, not only a disagreeing one: that is what the
         * server's loader does, and a compiler that is more permissive than the
         * runtime it feeds is a compiler whose output cannot be trusted to
         * describe the tree. The two texts are printed because the interesting
         * case is the one where they differ and nobody would have looked.
         */
        if( previous->kind == SSC_SYM_CONSTANT && current->kind == SSC_SYM_CONSTANT )
        {
            fprintf(stderr,
                    "sscompile: `^%s` is declared twice — %s says `%s`, %s says `%s`; a "
                    "constant means one thing\n",
                    current->name, previous->origin ? previous->origin : "?",
                    previous->text ? previous->text : "",
                    current->origin ? current->origin : "?", current->text ? current->text : "");
            problems++;
            continue;
        }

        /*
         * Rule 2 — `%name` says which variable, not which kind of variable.
         *
         * An ambiguity here is not a precedence question to settle in the
         * resolver; it is a name that has to be spelled differently. Both kinds
         * are named so the fix is obvious without a second lookup.
         */
        if( domain_count > 1 && previous->kind != current->kind &&
            previous->kind < SSC_SYM_KIND_COUNT && current->kind < SSC_SYM_KIND_COUNT &&
            in_domain[previous->kind] && in_domain[current->kind] )
        {
            fprintf(stderr,
                    "sscompile: `%%%s` is ambiguous — %s %d and %s %d share one RuneScript "
                    "name domain (content.ini `vardomain`), so `%%%s` cannot say which\n",
                    current->name, kind_label(previous->kind), previous->value,
                    kind_label(current->kind), current->value, current->name);
            problems++;
        }
    }
    return problems;
}

/*
 * The shared lookup. `allow_constant` is what separates the two entry points
 * below.
 *
 * Among the entries carrying the name, the answer is the lowest kind that
 * matches the request (any kind, when none was requested), and within one kind
 * the first loaded — the (name, kind) order the sorted table used to give,
 * with the tie inside one kind now broken by load order instead of by qsort.
 */
static const struct SSC_Symbol*
find_symbol(
    struct SSC_Symbols* symbols,
    const char* name,
    enum SSC_SymbolKind kind,
    int allow_constant)
{
    const struct SSC_Symbol* best = NULL;

    assert(symbols);
    assert(name);
    if( symbols->observe )
        symbols->observe(symbols->observe_context,
                         allow_constant ? SSC_QUERY_FIND : SSC_QUERY_VALUE, name, (int32_t)kind);
    for( int i = index_first(symbols, name); i >= 0; i = symbols->name_next[i] )
    {
        const struct SSC_Symbol* candidate = &symbols->entries[i];

        if( !allow_constant && candidate->kind == SSC_SYM_CONSTANT )
            continue;
        if( kind != SSC_SYM_UNKNOWN && candidate->kind != kind )
            continue;
        if( !best || candidate->kind < best->kind )
            best = candidate;
    }
    return best;
}

int
SSC_SymbolsValueKinds(
    struct SSC_Symbols* symbols,
    const char* name,
    const struct SSC_Symbol** out,
    int max)
{
    const struct SSC_Symbol* first_of_kind[SSC_SYM_KIND_COUNT];
    int found = 0;

    assert(symbols);
    assert(name);
    assert(out);
    assert(max > 0);

    if( symbols->observe )
        symbols->observe(symbols->observe_context, SSC_QUERY_KINDS, name, 0);
    memset(first_of_kind, 0, sizeof(first_of_kind));
    for( int i = index_first(symbols, name); i >= 0; i = symbols->name_next[i] )
    {
        const struct SSC_Symbol* candidate = &symbols->entries[i];

        if( candidate->kind == SSC_SYM_CONSTANT )
            continue;
        /* A type name is not a value either: the `inv` TYPE seed (118) beside
         * the inv 93 made every bare `inv` "ambiguous" while the lookup could
         * only ever take the inv. Where a type is wanted the operand says so
         * (arg_kind_hint SSC_SYM_TYPE, a header's param list). */
        if( candidate->kind == SSC_SYM_TYPE )
            continue;
        assert(candidate->kind < SSC_SYM_KIND_COUNT);
        /* An alias pack listing the same name twice in one namespace is one
         * kind, not two. */
        if( !first_of_kind[candidate->kind] )
            first_of_kind[candidate->kind] = candidate;
    }
    /* In the order a bare lookup takes them: lowest kind first. */
    for( int k = 0; k < SSC_SYM_KIND_COUNT; k++ )
    {
        if( !first_of_kind[k] )
            continue;
        if( found < max )
            out[found] = first_of_kind[k];
        found++;
    }
    return found;
}

const struct SSC_Symbol*
SSC_SymbolsFind(
    struct SSC_Symbols* symbols,
    const char* name,
    enum SSC_SymbolKind kind)
{
    return find_symbol(symbols, name, kind, 1);
}

const struct SSC_Symbol*
SSC_SymbolsFindValue(struct SSC_Symbols* symbols, const char* name)
{
    return find_symbol(symbols, name, SSC_SYM_UNKNOWN, 0);
}

/* ------------------------------------------------------------------ */
/* Loading                                                             */
/* ------------------------------------------------------------------ */

static void
strip_eol(char* line)
{
    size_t length = strlen(line);

    while( length && (line[length - 1] == '\n' || line[length - 1] == '\r' ||
                      line[length - 1] == ' ' || line[length - 1] == '\t') )
        line[--length] = '\0';
}

int
SSC_SymbolsLoadPack(
    struct SSC_Symbols* symbols,
    const char* path,
    enum SSC_SymbolKind kind)
{
    FILE* file = symbols_fopen(symbols, path);
    char line[512];
    int loaded = 0;

    if( !file )
        return -1;

    while( fgets(line, sizeof(line), file) )
    {
        char* cursor = line;
        char* equals;
        char* trailing;

        /* A generated pack carries a provenance header saying where its ids
         * came from and how to add one. Without comment support that header
         * has to be kept out of the file, which is where it is most useful. */
        while( *cursor == ' ' || *cursor == '\t' )
            cursor++;
        if( *cursor == '#' || (cursor[0] == '/' && cursor[1] == '/') )
            continue;

        equals = strchr(cursor, '=');
        if( !equals )
            continue;
        *equals = '\0';
        /* A trailing `//` comment. Layer-1 packs use one to carry the layer-0
         * name an alias stands in for (`3254=guard  // cache: guard1`), which
         * is what makes the line readable as an alias rather than as an
         * unexamined claim about an id. Cut it before the name is taken. */
        trailing = strstr(equals + 1, "//");
        if( trailing )
            *trailing = '\0';
        strip_eol(equals + 1);
        /* A trailing provenance suffix. An archive-level pack whose cache index
         * stores only a hash carries what it was hashed from beside the name --
         * `496=font_496 hashcode(1057075019)`,
         * `2584=tutorial_overlay_hint hashname("[clientscript,...]")`. That is
         * a note about the id, not part of the name, and a symbol name never
         * contains whitespace, so the name ends at the first space. Without
         * this cut, 13_fonts, 12_clientscripts, 8_sprites and 6_musictracks
         * loaded every entry under a name no script can spell -- which is how
         * `split_init(..., font_496)` came to fail against a pack that lists
         * font_496 on line 3. */
        {
            char* name = equals + 1;
            char* file_attr;
            char* rest;

            while( *name == ' ' || *name == '\t' )
                name++;
            rest = name + strcspn(name, " \t");
            /* A revision's pack line may end in `file("<path>")`: where the
             * group's files are when that is not its name. Kept on the entry
             * (an interface's member index is read from there). */
            file_attr = *rest ? strstr(rest + 1, "file(\"") : NULL;
            *rest = '\0';
            if( !*name )
                continue;
            if( SSC_SymbolsAdd(symbols, name, (int32_t)atoi(cursor), kind, NULL) )
            {
                loaded++;
                if( file_attr )
                {
                    char* start = file_attr + strlen("file(\"");
                    char* end = strchr(start, '"');

                    if( end && end > start )
                    {
                        *end = '\0';
                        symbols->entries[symbols->count - 1].file =
                            ToriMem_Strdup(ToriMem_Compiler(), start);
                    }
                }
            }
        }
    }
    fclose(file);
    return loaded;
}

int
SSC_SymbolsDefineConstant(
    struct SSC_Symbols* symbols,
    const char* name,
    const char* text,
    const char* origin)
{
    assert(symbols);
    assert(name);
    assert(text);
    assert(origin);

    if( !SSC_SymbolsAdd(symbols, name, 0, SSC_SYM_CONSTANT, text) )
        return 0;
    symbols->entries[symbols->count - 1].origin = ToriMem_Strdup(ToriMem_Compiler(), origin);
    return 1;
}

int
SSC_SymbolsLoadConstants(
    struct SSC_Symbols* symbols,
    const char* path)
{
    FILE* file = symbols_fopen(symbols, path);
    char line[1024];
    int loaded = 0;
    int line_number = 0;

    if( !file )
        return -1;

    while( fgets(line, sizeof(line), file) )
    {
        char* cursor = line;
        char* name;
        char* value;

        line_number++;
        while( *cursor == ' ' || *cursor == '\t' )
            cursor++;
        if( *cursor != '^' )
            continue;

        name = ++cursor;
        while( *cursor && *cursor != ' ' && *cursor != '\t' && *cursor != '=' )
            cursor++;
        if( !*cursor )
            continue;
        *cursor++ = '\0';

        while( *cursor == ' ' || *cursor == '\t' || *cursor == '=' )
            cursor++;
        value = cursor;
        strip_eol(value);

        /* The text is kept verbatim: a constant can expand to a number, a
         * string, a coord literal or another symbol's name, and which one is
         * only decidable where it is used. */
        if( SSC_SymbolsAdd(symbols, name, 0, SSC_SYM_CONSTANT, value) )
        {
            char origin[1200];

            /* Where it was declared, so SSC_SymbolsValidate can name both sites
             * of a duplicate. A constant is authored text; every other symbol
             * kind comes out of a generated index where "which line" answers
             * nothing. */
            snprintf(origin, sizeof(origin), "%s:%d", path, line_number);
            symbols->entries[symbols->count - 1].origin =
                ToriMem_Strdup(ToriMem_Compiler(), origin);
            loaded++;
        }
    }
    fclose(file);
    return loaded;
}

/*
 * Map a pack filename onto the namespace it describes.
 *
 * *Which* namespaces exist is the register's answer (src/content, and through
 * it a tree's `content.ini`); this only says which of the compiler's own symbol
 * kinds each one becomes. Unlisted packs load as SSC_SYM_UNKNOWN, which still
 * resolves for an unqualified reference.
 *
 * The filename table this replaced had `varp_mock.pack` hardcoded — the one place
 * in the compiler that knew a *specific tree's* filename. That is exactly the
 * coupling the register removes: a namespace is one file, `pack/<rev>/<ns>.pack`
 * (docs/CONTENT_PACK_PLAN.md §3), so there is nothing tree-specific left to list.
 */
enum SSC_SymbolKind
SSC_SymbolKindForNamespace(const char* ns)
{
    static const struct
    {
        const char* ns;
        enum SSC_SymbolKind kind;
    } k_map[] = {
        { "npc",       SSC_SYM_NPC       },
        { "obj",       SSC_SYM_OBJ       },
        { "loc",       SSC_SYM_LOC       },
        { "inv",       SSC_SYM_INV       },
        { "seq",       SSC_SYM_SEQ       },
        { "spotanim",  SSC_SYM_SPOTANIM  },
        /*
         * A namespace whose pack lists the archives of a cache index carries that
         * index in its name. The old spellings stay as aliases: another tree's
         * `content.ini` may still declare them, and an alias costs one line where
         * a missing one costs every symbol of that kind — which is exactly what
         * happened when these three were renamed and this table was not.
         */
        { "3_interfaces",     SSC_SYM_INTERFACE },
        { "4_soundeffects",   SSC_SYM_SYNTH     },
        { "11_musicjingles",  SSC_SYM_JINGLE    },
        { "12_clientscripts", SSC_SYM_SCRIPT    },
        { "13_fonts",         SSC_SYM_FONTMETRICS },
        { "interface", SSC_SYM_INTERFACE },
        { "component", SSC_SYM_COMPONENT },
        { "varp",      SSC_SYM_VARP      },
        { "varbit",    SSC_SYM_VARBIT    },
        { "varn",      SSC_SYM_VARN      },
        { "vars",      SSC_SYM_VARS      },
        { "enum",      SSC_SYM_ENUM      },
        { "struct",    SSC_SYM_STRUCT    },
        { "dbtable",   SSC_SYM_DBTABLE   },
        /* Listed for the shadowing, not for completeness: 102 dbrows in this
         * tree are named after the obj they describe, and an unlisted pack
         * loads as UNKNOWN, which answers a lookup of any kind. See
         * SSC_SYM_DBROW for what that cost. */
        { "dbrow",     SSC_SYM_DBROW     },
        { "param",     SSC_SYM_PARAM     },
        { "category",  SSC_SYM_CATEGORY  },
        { "synth",     SSC_SYM_SYNTH     },
        { "midi",      SSC_SYM_JINGLE    },
        { "jingle",    SSC_SYM_JINGLE    },
        { "stat",      SSC_SYM_STAT      },
        { "fontmetrics", SSC_SYM_FONTMETRICS },
        { "script",    SSC_SYM_SCRIPT    },
    };
    size_t i;

    for( i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++ )
    {
        if( strcmp(ns, k_map[i].ns) == 0 )
            return k_map[i].kind;
    }
    return SSC_SYM_UNKNOWN;
}

/**
 * 1 when this index names the *archives* of a cache index rather than records
 * inside one — `pack/<rev>/7_models.pack`, `pack/<rev>/2_configs.pack`. The register states it
 * as `cache_index`, so this reads the fact rather than pattern-matching the name.
 */
static int
pack_is_archive_level(const char* filename)
{
    static struct ContentRegister registry;
    static int loaded;
    const struct ContentNamespace* ns;

    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }
    ns = ContentRegister_ForPackFile(&registry, filename);
    return ns && ns->cache_index >= 0;
}

/* Does the register name this pack file's namespace at all? */
static int
pack_is_registered(const char* filename)
{
    static struct ContentRegister registry;
    static int loaded;

    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }
    return ContentRegister_ForPackFile(&registry, filename) != NULL;
}

static enum SSC_SymbolKind
kind_for_pack(const char* filename)
{
    static struct ContentRegister registry;
    static int loaded;
    const struct ContentNamespace* ns;

    /* Defaults only: the compiler is handed `--pack DIR` paths rather than a
     * tree root, so it has no `content.ini` to read. The defaults are the union
     * of what every consumer knows, which is what makes them safe here — a
     * namespace a tree adds without telling the compiler simply resolves
     * unqualified, exactly as an unlisted pack always did. */
    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }

    ns = ContentRegister_ForPackFile(&registry, filename);
    if( !ns )
        return SSC_SYM_UNKNOWN;
    return SSC_SymbolKindForNamespace(ns->name);
}

static int
has_suffix(
    const char* name,
    const char* suffix)
{
    size_t name_length = strlen(name);
    size_t suffix_length = strlen(suffix);

    return name_length >= suffix_length && strcmp(name + name_length - suffix_length, suffix) == 0;
}

int
SSC_DirEntryIsDir(
    const struct dirent* entry,
    const char* path)
{
    struct stat info;

    assert(entry);
    assert(path);
    /*
     * d_type first: it costs nothing, and a stat() per entry was what made every
     * walk of server/scripts pay for the ~50,000 selftest screenshots under it.
     * MinGW's dirent has no d_type, and a filesystem may answer DT_UNKNOWN (or a
     * symlink, which stat follows), so stat() is the fallback, not the rule.
     */
#ifdef DT_DIR
    if( entry->d_type == DT_DIR )
        return 1;
    if( entry->d_type == DT_REG )
        return 0;
#endif
    if( stat(path, &info) != 0 )
        return -1;
    return (info.st_mode & S_IFDIR) != 0;
}

/** SSC_DirEntryIsDir, through the build's asker when it set one. */
static int
symbols_entry_is_dir(
    const struct SSC_Symbols* symbols,
    const struct dirent* entry,
    const char* path)
{
    if( symbols->entry_is_dir )
        return symbols->entry_is_dir(symbols->observe_context, entry, path);
    return SSC_DirEntryIsDir(entry, path);
}

/*
 * Every file and directory the loaders read goes through these two, so an
 * incremental build (ssc_build.c) learns the complete set of symbol inputs
 * without a second list of them that could drift. A probe that finds nothing
 * reports the directory it looked in: a file appearing there changes that
 * directory's mtime, which is how "a compack now exists" is noticed.
 */
static FILE*
symbols_fopen(
    const struct SSC_Symbols* symbols,
    const char* path)
{
    FILE* file = fopen(path, "rb");

    if( symbols->observe_input )
    {
        if( file )
        {
            symbols->observe_input(symbols->observe_context, path, 0);
        }
        else
        {
            char dir[1024];
            char* slash;

            snprintf(dir, sizeof(dir), "%s", path);
            slash = strrchr(dir, '/');
            if( slash )
            {
                *slash = '\0';
                symbols->observe_input(symbols->observe_context, dir, 1);
            }
        }
    }
    return file;
}

static DIR*
symbols_opendir(
    const struct SSC_Symbols* symbols,
    const char* dir)
{
    DIR* handle = opendir(dir);

    if( handle && symbols->observe_input )
        symbols->observe_input(symbols->observe_context, dir, 1);
    return handle;
}

int
SSC_IsPackRevConfigDir(const char* dir)
{
    DIR* handle;
    struct dirent* entry;
    int found = 0;

    assert(dir);
    handle = opendir(dir);
    if( !handle )
        return 0;
    while( !found && (entry = readdir(handle)) != NULL )
    {
        size_t length = strlen(entry->d_name);

        found = length > strlen(SSC_PACK_REVCONFIG_PREFIX) + 4 &&
                strncmp(entry->d_name, SSC_PACK_REVCONFIG_PREFIX,
                        strlen(SSC_PACK_REVCONFIG_PREFIX)) == 0 &&
                strcmp(entry->d_name + length - 4, ".ini") == 0;
    }
    closedir(handle);
    return found;
}

int
SSC_SymbolsLoadPackFile(
    struct SSC_Symbols* symbols,
    const char* path)
{
    const char* base;
    const char* slash;

    assert(symbols);
    assert(path);

    base = path;
    for( slash = path; *slash; slash++ )
    {
        if( *slash == '/' || *slash == '\\' )
            base = slash + 1;
    }
    return SSC_SymbolsLoadPack(symbols, path, kind_for_pack(base));
}

/*
 * Is `dir` the tree's own revision folder, `<root>/pack/<rev>` with `<rev>` the
 * root's meta.ini rev_name (RSCache_TreeRev)? Writes `<root>` into `root`.
 */
static int
ssc_tree_pack_dir(
    const char* dir,
    char* root,
    size_t root_size)
{
    char rev[256];
    const char* slash = strrchr(dir, '/');
    size_t length;

    if( !slash || slash == dir )
        return 0;
    length = (size_t)(slash - dir);
    if( length < 5 || strncmp(slash - 5, "/pack", 5) != 0 || length - 5 >= root_size )
        return 0;
    snprintf(root, root_size, "%.*s", (int)(length - 5), dir);
    return RSCache_TreeRev(root, rev, sizeof(rev)) && strcmp(rev, slash + 1) == 0;
}

/*
 * One `<ns>.names` table: `dir` is the tree's revision folder `<root>/pack/<rev>`
 * or `<root>/ported/<lane>/pack`. Its rows, with the ids every reader gives them
 * (rscache_nameids.h), added as `kind`. The loader reads the namespace's other
 * tables too (their pins and the high-water mark decide this table's ids), so
 * each is reported as an input.
 */
static int
load_names_table(
    struct SSC_Symbols* symbols,
    const char* dir,
    const char* file,
    enum SSC_SymbolKind kind)
{
    char root[1024];
    char lane[256];
    char ns[128];
    struct RSCache_NameIds ids;
    char err[1600];
    size_t length = strlen(dir);
    int lane_index = -1;
    int loaded = 0;
    const char* ported;

    snprintf(ns, sizeof(ns), "%.*s", (int)(strlen(file) - strlen(".names")), file);
    lane[0] = '\0';
    /* A world's own table (configs/torirs/<ns>.names, in a folder `.revision`
     * marks): pins only, read by the same line rule. */
    if( ssc_revision_dir(dir) )
    {
        char path[1600];
        const char* configs = strstr(dir, "/configs/");

        /* `<root>/configs/<world>`: read after the tree's tables, so the
         * world's own server-only names number after the tree's. */
        snprintf(path, sizeof(path), "%s/%s", dir, file);
        if( !configs || strchr(configs + strlen("/configs/"), '/') )
        {
            fprintf(stderr, "sscompile: %s: a world's name table is configs/<world>/<ns>.names\n",
                    path);
            return -1;
        }
        snprintf(root, sizeof(root), "%.*s", (int)(configs - dir), dir);
        if( !RSCache_NameIdsLoadWorld(root, ns, path, &ids, err, (int)sizeof(err)) )
        {
            fprintf(stderr, "sscompile: %s\n", err);
            return -1;
        }
        if( symbols->observe_input )
            symbols->observe_input(symbols->observe_context, path, 0);
        for( int r = 0; r < ids.count; r++ )
        {
            if( ids.rows[r].lane != RSCACHE_NAMEIDS_WORLD )
                continue;
            if( SSC_SymbolsAdd(symbols, ids.rows[r].name, (int32_t)ids.rows[r].id, kind, NULL) )
                loaded++;
        }
        RSCache_NameIdsFree(&ids);
        return loaded;
    }
    /* `<root>/pack/<rev>` -> root; `<root>/ported/<lane>/pack` -> root and
     * lane. A table anywhere else is in no place a reader numbers it. */
    if( !ssc_tree_pack_dir(dir, root, sizeof(root)) )
    {
        ported = strstr(dir, "/ported/");
        if( length < 5 || strcmp(dir + length - 5, "/pack") != 0 || !ported ||
            strchr(ported + 8, '/') != dir + length - 5 )
        {
            fprintf(stderr,
                    "sscompile: %s/%s: a name table is the tree's pack/<rev>/<ns>.names, a "
                    "lane's (ported/<lane>/pack/), or a world's own (in a .revision folder)\n",
                    dir, file);
            return -1;
        }
        snprintf(root, sizeof(root), "%.*s", (int)(ported - dir), dir);
        snprintf(lane, sizeof(lane), "%.*s", (int)(length - 5 - (size_t)(ported + 8 - dir)),
                 ported + 8);
    }
    if( !RSCache_NameIdsLoad(root, ns, &ids, err, (int)sizeof(err)) )
    {
        fprintf(stderr, "sscompile: %s\n", err);
        return -1;
    }
    if( lane[0] )
    {
        lane_index = -2;
        for( int l = 0; l < ids.lane_count; l++ )
        {
            if( strcmp(ids.lanes[l], lane) == 0 )
                lane_index = l;
        }
    }
    if( symbols->observe_input )
    {
        char path[1600];

        snprintf(path, sizeof(path), "%s/%s", dir, file);
        symbols->observe_input(symbols->observe_context, path, 0);
    }
    for( int r = 0; r < ids.count; r++ )
    {
        if( ids.rows[r].lane != lane_index )
            continue;
        if( SSC_SymbolsAdd(symbols, ids.rows[r].name, (int32_t)ids.rows[r].id, kind, NULL) )
            loaded++;
    }
    RSCache_NameIdsFree(&ids);
    return loaded;
}

int
SSC_SymbolsLoadPackDir(
    struct SSC_Symbols* symbols,
    const char* dir)
{
    DIR* handle = symbols_opendir(symbols, dir);
    struct dirent* entry;
    int loaded = 0;
    /* The tree's revision folder (`pack/osrs243/`) holds its source tables
     * beside the pack revconfig the generator writes from them
     * (tools/pack_revconfig_init.py). Only the sources are symbols: its
     * folders (`tables/`) restate them by side, `2_configs.client.pack` and
     * `*.server.pack` restate the groups with their tables, and an index pack
     * no namespace registers (`24_gamevals`, `32_server`, `34_mapspawns`) is
     * the layout's own. */
    int revision_folder = SSC_IsPackRevConfigDir(dir);

    if( !handle )
        return -1;

    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        int count;
        enum SSC_SymbolKind kind;

        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        /*
         * Recurse. `SSC_SymbolsLoadConstantDir` below already does, and this one
         * not doing so is why nothing under a subdirectory was ever reachable.
         */
        if( symbols_entry_is_dir(symbols, entry, path) == 1 )
        {
            if( revision_folder )
                continue;
            /*
             * Not a pack revconfig's directory (`pack/<name>/`, which
             * tools/pack_revconfig_init.py writes and `torirspack build`
             * reads; docs/PACK_REVCONFIG.md). Its tables restate the tree's
             * own (`.alloc` ledgers split by side, every included lane's
             * member index as `tables/<lane>.<type>.compack`), so reading
             * them gave a compile with no `--lane` the lane records' names
             * and made what a compile produces depend on whether, and for
             * which lanes, a revconfig had been generated in the tree
             * since. The directory is reported, not read: an ini removed
             * from it changes its mtime, which is what makes the next
             * incremental build read it again.
             */
            /*
             * Nor a revision's own folder (`configs/osrs1/`, `pack/osrs1/`: it
             * holds `.revision`). Its names are that revision's, and they
             * collide with this tree's: `configs/osrs1/groups.pack` says
             * `5=inv`, the config *group*, under no kind, so every untyped
             * `inv` in a 243 compile resolved to 5 instead of the inv 93
             * (inv_setvar wrote a container nothing reads; selftest charge
             * vars and ::hunterrun). A revision compiles its own scripts with
             * its own names (`--sources`); nothing here inherits them.
             */
            if( entry->d_name[0] != '.' && (SSC_IsPackRevConfigDir(path) || ssc_revision_dir(path)) )
            {
                if( symbols->observe_input )
                    symbols->observe_input(symbols->observe_context, path, 1);
                continue;
            }
            if( entry->d_name[0] != '.' )
            {
                int nested = SSC_SymbolsLoadPackDir(symbols, path);

                if( nested > 0 )
                    loaded += nested;
            }
            continue;
        }
        /*
         * Three extensions, because there are two levels of index plus our
         * names: `pack/<rev>/7_models.pack` names the archives of a cache index,
         * `configs/all.npc.compack` names the records inside one archive, and
         * `pack/<rev>/<ns>.names` (above) holds our names, which the build numbers.
         * Filtering on `.pack` alone silently dropped every config type;
         * dropping `.names` would load a server dbtable's columns typed and
         * lose the table's own name.
         */
        if( has_suffix(entry->d_name, ".names") )
        {
            /* Our names: the build numbers them (rscache_nameids.h), so the
             * table is read through the one loader every reader shares. */
            count = load_names_table(symbols, dir, entry->d_name, kind_for_pack(entry->d_name));
            if( count > 0 )
                loaded += count;
            continue;
        }
        if( !has_suffix(entry->d_name, ".pack") && !has_suffix(entry->d_name, ".compack") )
            continue;
        if( revision_folder && has_suffix(entry->d_name, ".pack") )
        {
            const char* dot = strchr(entry->d_name, '.');
            int digit = entry->d_name[0] >= '0' && entry->d_name[0] <= '9';

            if( dot != entry->d_name + strlen(entry->d_name) - 5 ||
                (digit && !pack_is_registered(entry->d_name)) )
                continue;
        }
        kind = kind_for_pack(entry->d_name);
        /*
         * An *archive-level* index whose names the language cannot refer to is not
         * a symbol source.
         *
         * `pack/` holds one index per cache index. Some of those do name symbols —
         * `3_interfaces.pack` is archive-level and interfaces are addressable — but
         * most name things RuneScript has no way to mention: 61,615 models, 8,534
         * sprites, and `2_configs.pack`, whose twenty entries are config *group*
         * names. Loading those files every name under SSC_SYM_UNKNOWN, where an
         * unqualified lookup can pick one up: `2_configs.pack` says `5=inv` while
         * `configs/all.inv.compack` says `93=inv`, and the wrong one won — silently,
         * in ten places across the compiled scripts.
         *
         * The test is both halves. A member-level index with no kind (`hitsplat`)
         * still loads, because its names *are* referenced and resolve unqualified.
         */
        if( kind == SSC_SYM_UNKNOWN && pack_is_archive_level(entry->d_name) )
            continue;
        count = SSC_SymbolsLoadPack(symbols, path, kind);
        if( count > 0 )
            loaded += count;
    }
    closedir(handle);
    return loaded;
}

/**
 * Component symbols, composed the way the client addresses a component.
 *
 * There is no `pack/component.pack` to read — it was removed once the cache's own
 * component names went into `interfaces/<name>.compack`, which is the member index
 * over exactly those children. A compack binds a *local* child id, so loading one
 * directly would bind `items` to 12 rather than to bankmain's twelfth child. The id
 * is `(interface << 16) | child`, and composing it needs both files:
 * `pack/<rev>/3_interfaces.pack` says `bankmain` is 12, the compack says `items` is child
 * 12, and the symbol is 786444.
 *
 * Call after the pack directories, since it reads the interface symbols they load.
 * Mirrors `load_component_symbols` in `src/torirsserver/torirs_server_content.c` — the server
 * was taught this and the compiler was not, which is why every component reference
 * in RuneScript stopped resolving.
 */
int
SSC_SymbolsLoadComponentDir(
    struct SSC_Symbols* symbols,
    const char* content_dir)
{
    int loaded = 0;
    int scanned = 0;

    /* Snapshot the interface ids first: loading children appends to `entries`,
     * which may realloc it out from under a live pointer. */
    for( int i = 0; i < symbols->count; i++ )
    {
        if( symbols->entries[i].kind == SSC_SYM_INTERFACE )
            scanned++;
    }
    if( scanned == 0 )
        return 0;

    struct
    {
        char name[SSC_MAX_NAME];
        char file[SSC_MAX_NAME];
        int id;
    }* ifaces = ToriMem_Calloc(ToriMem_Compiler(), (size_t)scanned, sizeof(*ifaces));
    int count = 0;

    for( int i = 0; i < symbols->count && count < scanned; i++ )
    {
        if( symbols->entries[i].kind != SSC_SYM_INTERFACE )
            continue;
        snprintf(ifaces[count].name, sizeof(ifaces[count].name), "%s",
                 symbols->entries[i].name);
        snprintf(ifaces[count].file, sizeof(ifaces[count].file), "%s",
                 symbols->entries[i].file ? symbols->entries[i].file : symbols->entries[i].name);
        ifaces[count].id = symbols->entries[i].value;
        count++;
    }

    for( int i = 0; i < count; i++ )
    {
        struct SSC_Symbols children;
        char path[1024];

        if( ifaces[i].id < 0 )
            continue;
        snprintf(path, sizeof(path), "%s/interfaces/%s.compack", content_dir,
                 ifaces[i].file);
        SSC_SymbolsInit(&children);
        children.observe_input = symbols->observe_input;
        children.entry_is_dir = symbols->entry_is_dir;
        children.observe_context = symbols->observe_context;
        if( SSC_SymbolsLoadPack(&children, path, SSC_SYM_COMPONENT) > 0 )
        {
            for( int c = 0; c < children.count; c++ )
            {
                char full[SSC_MAX_NAME];

                if( children.entries[c].value < 0 || children.entries[c].value > 0xffff )
                    continue;
                snprintf(full, sizeof(full), "%s:%s", ifaces[i].name,
                         children.entries[c].name);
                if( SSC_SymbolsAdd(symbols, full,
                                   (ifaces[i].id << 16) | children.entries[c].value,
                                   SSC_SYM_COMPONENT, NULL) )
                    loaded++;
            }
        }
        SSC_SymbolsFree(&children);
    }
    ToriMem_Free(ToriMem_Compiler(), ifaces);
    return loaded;
}

int
SSC_SymbolsLoadConstantDir(
    struct SSC_Symbols* symbols,
    const char* dir)
{
    DIR* handle = symbols_opendir(symbols, dir);
    struct dirent* entry;
    int loaded = 0;

    if( !handle )
        return -1;

    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        int is_dir;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        is_dir = symbols_entry_is_dir(symbols, entry, path);
        if( is_dir < 0 )
            continue;

        if( is_dir )
        {
            int count = ssc_revision_dir(path) ? 0 : SSC_SymbolsLoadConstantDir(symbols, path);

            if( count > 0 )
                loaded += count;
        }
        else if( has_suffix(entry->d_name, ".constant") )
        {
            int count = SSC_SymbolsLoadConstants(symbols, path);

            if( count > 0 )
                loaded += count;
        }
    }
    closedir(handle);
    return loaded;
}

/* ------------------------------------------------------------------ */
/* Database columns                                                    */
/* ------------------------------------------------------------------ */

/*
 * `.dbtable` configs, which are the only source of column indices.
 *
 *   [magic_spell_table]
 *   column=spell,int,INDEXED,REQUIRED
 *   column=spellcom,component
 *
 * A column's id is its POSITION among the block's `column=` lines. The cache
 * export (`configs/all.dbtable`, written by cachepack in the same grammar) has
 * holes in its numbering, and says so with a line per hole that occupies its
 * position and names nothing:
 *
 *   [poh_room]
 *   column=name,string
 *   column=col1,ABSENT
 *   ...
 *   column=source_offset,int,int
 *
 * A `table:column` reference compiles to (table << 12) | (column << 4), matching
 * how DbOps.ts unpacks it; the low nibble is a tuple index the corpus does not
 * use. The table id comes from the dbtable symbol packs, so those have to be
 * loaded first. One grammar for both means scripts query imported cache tables
 * without a second, hand-transcribed schema.
 *
 * The retired machine spelling (`columns=` / `columndef=<id>:<name>,...`) is
 * refused by name: read positionally it would compose nothing, and a tree that
 * still carries it is one cachepack has not re-unpacked.
 */
static int
column_is_absent(const char* types)
{
    const char* scan = types;
    size_t length = strlen("ABSENT");

    while( scan && *scan )
    {
        const char* end = strchr(scan, ',');
        size_t token = end ? (size_t)(end - scan) : strlen(scan);

        if( token == length && strncmp(scan, "ABSENT", length) == 0 )
            return 1;
        scan = end ? end + 1 : NULL;
    }
    return 0;
}

static int
load_dbtable_file(
    struct SSC_Symbols* symbols,
    const char* path)
{
    FILE* file = symbols_fopen(symbols, path);
    char line[8192];
    char table_name[SSC_MAX_NAME] = "";
    int32_t table_id = -1;
    int column_index = 0;
    int loaded = 0;
    int retired_reported = 0;

    if( !file )
        return 0;

    while( fgets(line, sizeof(line), file) )
    {
        char* cursor = line;

        while( *cursor == ' ' || *cursor == '\t' )
            cursor++;
        strip_eol(cursor);

        if( *cursor == '[' )
        {
            char* close = strchr(cursor, ']');
            const struct SSC_Symbol* table;

            if( !close )
                continue;
            *close = '\0';
            snprintf(table_name, sizeof(table_name), "%s", cursor + 1);
            table = SSC_SymbolsFind(symbols, table_name, SSC_SYM_DBTABLE);
            table_id = table ? table->value : -1;
            column_index = 0;
            continue;
        }

        if( strncmp(cursor, "columndef=", 10) == 0 || strncmp(cursor, "columns=", 8) == 0 )
        {
            if( !retired_reported )
                fprintf(stderr,
                        "sscompile: %s: `columndef=` / `columns=` is the retired machine "
                        "grammar; column ids are positional `column=` lines now — re-run "
                        "`cachepack unpack --types dbtable,dbrow`\n",
                        path);
            retired_reported = 1;
            continue;
        }
        if( strncmp(cursor, "column=", 7) != 0 )
            continue;
        /*
         * `column=default` / `column=empty` (content/content_value.h): a table
         * stating no columns. Read as values they were a column named "default"
         * (or "empty"), composed into a `table:default` symbol a script could
         * reference and get column 0.
         */
        if( ContentValue_IsMarker(ContentValue_LineMarker(cursor, 7)) )
            continue;

        {
            char* name = cursor + 7;
            char* comma = strchr(name, ',');
            char qualified[SSC_MAX_NAME];
            int field_index = column_index++;
            /*
             * Everything after the column name — its declared types and flags,
             * `string` or `coord,int,int,int,LIST` — kept because `db_getfield`
             * pushes onto the stack the FIRST of those types names, and nothing
             * else in the compiler can know that. Dropping it made a string
             * column read inside a string literal compile a TOSTRING over an
             * empty int stack; see `last_dbcolumn_types` in ssc_compile.c.
             */
            const char* types = NULL;

            if( comma )
            {
                *comma = '\0';
                types = comma + 1;
            }
            /* A hole: its position is counted above, and it names nothing. */
            if( types && column_is_absent(types) )
                continue;
            if( field_index > 255 )
                continue;
            if( table_id >= 0 && *name )
            {
                int32_t ref;

                /* A client-range table keeps Jagex's packing, bit for bit; a
                 * server-only one gets the server's column handle
                 * (ss_dbcolumn.h), which only a server script carries. */
                if( table_id < SS_DBCOLUMN_SERVER_BASE )
                    ref = (table_id << 12) | (field_index << 4);
                else if( SS_DbColumnTableFits(table_id) && field_index < SS_DBCOLUMN_COLUMNS )
                    ref = SS_DbColumnRef(table_id, field_index);
                else
                {
                    fprintf(stderr,
                            "sscompile: %s: `%s:%s` (table %d, column %d) is past what a "
                            "server column handle holds (%d server-only tables, %d "
                            "columns); not declared\n",
                            path, table_name, name, (int)table_id, field_index,
                            SS_DBCOLUMN_SERVER_TABLES, SS_DBCOLUMN_COLUMNS);
                    continue;
                }
                snprintf(qualified, sizeof(qualified), "%s:%s", table_name, name);
                if( SSC_SymbolsAdd(
                        symbols,
                        qualified,
                        ref,
                        SSC_SYM_DBCOLUMN,
                        types) )
                    loaded++;
            }
        }
    }
    fclose(file);
    return loaded;
}

int
SSC_SymbolsLoadDbTableDir(
    struct SSC_Symbols* symbols,
    const char* dir)
{
    DIR* handle = symbols_opendir(symbols, dir);
    struct dirent* entry;
    int loaded = 0;

    if( !handle )
        return -1;

    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        int is_dir;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        is_dir = symbols_entry_is_dir(symbols, entry, path);
        if( is_dir < 0 )
            continue;

        if( is_dir )
        {
            int count = ssc_revision_dir(path) ? 0 : SSC_SymbolsLoadDbTableDir(symbols, path);

            if( count > 0 )
                loaded += count;
        }
        else if( has_suffix(entry->d_name, ".dbtable") )
        {
            loaded += load_dbtable_file(symbols, path);
        }
    }
    closedir(handle);
    return loaded;
}

/* ------------------------------------------------------------------ */
/* Carrier varps                                                       */
/* ------------------------------------------------------------------ */

/*
 * Which varps have varbits packed into them.
 *
 * The relation is one key — `basevar=` on a varbit record — and it exists in
 * exactly one place, `configs/all.<varbit>`, written by `cachepack unpack` out of
 * config group 14. Nothing here re-derives it, guesses it, or keeps a list; the
 * compiler reads the same file `torirs_server_varbit.c`'s header calls the authority.
 *
 * The filename is composed from the register rather than typed, so a tree that
 * spells the namespace differently is still read: `ContentRegister` says which
 * namespace becomes SSC_SYM_VARBIT and the record file is `all.<that>`, the same
 * convention `all.<ns>.compack` already follows one level down.
 */
static const char*
varbit_namespace(void)
{
    static struct ContentRegister registry;
    static int loaded;

    if( !loaded )
    {
        ContentRegister_Defaults(&registry);
        loaded = 1;
    }
    for( int i = 0; i < registry.count; i++ )
    {
        if( SSC_SymbolKindForNamespace(registry.entries[i].name) == SSC_SYM_VARBIT )
            return registry.entries[i].name;
    }
    return NULL;
}

static struct SSC_VarpCarrier*
carrier_slot(
    struct SSC_Symbols* symbols,
    int32_t varp)
{
    for( int i = 0; i < symbols->carrier_count; i++ )
    {
        if( symbols->carriers[i].varp == varp )
            return &symbols->carriers[i];
    }
    if( symbols->carrier_count == symbols->carrier_capacity )
    {
        int next = symbols->carrier_capacity ? symbols->carrier_capacity * 2 : 256;
        struct SSC_VarpCarrier* grown = (struct SSC_VarpCarrier*)ToriMem_Realloc(
            ToriMem_Compiler(), symbols->carriers, (size_t)next * sizeof(*grown));

        symbols->carriers = grown;
        symbols->carrier_capacity = next;
    }
    {
        struct SSC_VarpCarrier* slot = &symbols->carriers[symbols->carrier_count++];

        memset(slot, 0, sizeof(*slot));
        slot->varp = varp;
        return slot;
    }
}

const struct SSC_VarpCarrier*
SSC_SymbolsCarrier(
    const struct SSC_Symbols* symbols,
    int32_t varp)
{
    assert(symbols);
    if( symbols->observe )
        symbols->observe(symbols->observe_context, SSC_QUERY_CARRIER, "", varp);
    for( int i = 0; i < symbols->carrier_count; i++ )
    {
        if( symbols->carriers[i].varp == varp )
            return &symbols->carriers[i];
    }
    return NULL;
}

int
SSC_SymbolsVarbitWidth(
    const struct SSC_Symbols* symbols,
    int32_t varbit)
{
    assert(symbols);
    if( symbols->observe )
        symbols->observe(symbols->observe_context, SSC_QUERY_VARBIT_WIDTH, "", varbit);
    if( varbit < 0 )
        return 0;
    if( varbit >= SSC_ID_SERVER_BASE )
    {
        varbit -= SSC_ID_SERVER_BASE;
        return varbit < symbols->varbit_width_server_capacity
                   ? symbols->varbit_widths_server[varbit]
                   : 0;
    }
    if( varbit >= symbols->varbit_width_capacity )
        return 0;
    return symbols->varbit_widths[varbit];
}

/* Grow one range of the width table to hold index `at`. */
static void
varbit_width_grow(
    uint8_t** widths,
    int* capacity,
    int at,
    int first)
{
    int next = *capacity ? *capacity : first;
    uint8_t* grown;

    if( at < *capacity )
        return;
    while( next <= at )
        next *= 2;
    grown = (uint8_t*)ToriMem_Realloc(ToriMem_Compiler(), *widths, (size_t)next);
    assert(grown);
    memset(grown + *capacity, 0, (size_t)(next - *capacity));
    *widths = grown;
    *capacity = next;
}

/* A record's range, kept by the varbit's id. A name no pack carries has no id
 * to keep it under, and nothing can write that varbit by name either. */
static void
varbit_width_record(
    struct SSC_Symbols* symbols,
    const char* varbit_name,
    int start_bit,
    int end_bit)
{
    const struct SSC_Symbol* varbit;
    int width = end_bit - start_bit + 1;

    if( start_bit < 0 || width < 1 || width > 32 )
        return;
    varbit = SSC_SymbolsFind(symbols, varbit_name, SSC_SYM_VARBIT);
    if( !varbit || varbit->value < 0 )
        return;
    if( varbit->value >= SSC_ID_SERVER_BASE )
    {
        int at = varbit->value - SSC_ID_SERVER_BASE;

        varbit_width_grow(&symbols->varbit_widths_server, &symbols->varbit_width_server_capacity,
                          at, 64);
        symbols->varbit_widths_server[at] = (uint8_t)width;
        return;
    }
    varbit_width_grow(&symbols->varbit_widths, &symbols->varbit_width_capacity, varbit->value,
                      32768);
    symbols->varbit_widths[varbit->value] = (uint8_t)width;
}

int
SSC_SymbolsLoadVarbitBases(
    struct SSC_Symbols* symbols,
    const char* dir)
{
    const char* ns = varbit_namespace();
    char path[1024];
    FILE* file;
    char line[512];
    char varbit_name[SSC_MAX_NAME] = "";
    int start_bit = -1;
    int end_bit = -1;
    int32_t base = -1;

    if( !ns )
        return -1;
    assert(symbols);
    assert(dir);
    snprintf(path, sizeof(path), "%s/all.%s", dir, ns);
    file = symbols_fopen(symbols, path);
    if( !file )
        return -1;

    /*
     * The keys arrive in whichever order the record states them, so a block is
     * only committed when the next header (or EOF) proves it complete. Committing
     * on `basevar=` alone would drop the bit range from the diagnostic for every
     * record that states the range afterwards.
     */
#define COMMIT_VARBIT()                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( *varbit_name )                                                                         \
            varbit_width_record(symbols, varbit_name, start_bit, end_bit);                         \
        if( base >= 0 && *varbit_name )                                                            \
        {                                                                                          \
            struct SSC_VarpCarrier* slot = carrier_slot(symbols, base);                            \
                                                                                                   \
            if( slot )                                                                             \
            {                                                                                      \
                if( slot->sample_count < SSC_CARRIER_SAMPLES )                                     \
                {                                                                                  \
                    int s = slot->sample_count++;                                                  \
                                                                                                   \
                    snprintf(slot->sample[s], sizeof(slot->sample[s]), "%s", varbit_name);          \
                    slot->sample_start[s] = start_bit;                                             \
                    slot->sample_end[s] = end_bit;                                                 \
                }                                                                                  \
                slot->bits++;                                                                      \
            }                                                                                      \
        }                                                                                          \
        base = -1;                                                                                 \
        start_bit = -1;                                                                            \
        end_bit = -1;                                                                              \
    } while( 0 )

    while( fgets(line, sizeof(line), file) )
    {
        char* cursor = line;

        while( *cursor == ' ' || *cursor == '\t' )
            cursor++;
        strip_eol(cursor);

        if( *cursor == '[' )
        {
            char* close = strchr(cursor, ']');

            COMMIT_VARBIT();
            if( !close )
                continue;
            *close = '\0';
            snprintf(varbit_name, sizeof(varbit_name), "%s", cursor + 1);
            continue;
        }
        /* `basevar=default`, `startbit=default` (content/content_value.h): the
         * record does not state it, so it stays -1 -- "no carrier", "no bit".
         * `atoi` read the bits as 0, a real bit. */
        {
            char* equals = strchr(cursor, '=');
            size_t prefix = equals ? (size_t)(equals - cursor) + 1 : 0;

            if( equals && ContentValue_IsMarker(ContentValue_LineMarker(cursor, prefix)) )
                continue;
        }
        if( strncmp(cursor, "basevar=", 8) == 0 )
        {
            const struct SSC_Symbol* varp =
                SSC_SymbolsFind(symbols, cursor + 8, SSC_SYM_VARP);

            base = varp ? varp->value : -1;
        }
        else if( strncmp(cursor, "startbit=", 9) == 0 )
            start_bit = atoi(cursor + 9);
        else if( strncmp(cursor, "endbit=", 7) == 0 )
            end_bit = atoi(cursor + 7);
    }
    COMMIT_VARBIT();
#undef COMMIT_VARBIT
    fclose(file);
    return symbols->carrier_count;
}

/*
 * `wholewrite=allow` / `wholeread=allow` on a `[varp]` block. Returns 1 when it
 * was recorded.
 *
 * `reads_only` picks which of the two lists it lands in. They are separate all
 * the way down rather than one flag with a level, because the question each
 * answers is different: a whole write destroys a neighbour's variable, a whole
 * read merely gives back the packed word. A single key would have meant buying
 * silence on the second by opening the first.
 */
static int
exempt_varp(
    struct SSC_Symbols* symbols,
    int32_t varp,
    int reads_only)
{
    int32_t** list = reads_only ? &symbols->read_exempt : &symbols->exempt;
    int* count = reads_only ? &symbols->read_exempt_count : &symbols->exempt_count;
    int* capacity = reads_only ? &symbols->read_exempt_capacity : &symbols->exempt_capacity;

    for( int i = 0; i < *count; i++ )
    {
        if( (*list)[i] == varp )
            return 0;
    }
    if( *count == *capacity )
    {
        int next = *capacity ? *capacity * 2 : 16;
        int32_t* grown =
            (int32_t*)ToriMem_Realloc(ToriMem_Compiler(), *list, (size_t)next * sizeof(*grown));

        *list = grown;
        *capacity = next;
    }
    (*list)[(*count)++] = varp;
    /* Only a varp that *is* a carrier gets the flag — an exemption on a varp
     * nothing is based on has nothing to exempt, and the list above keeps it so
     * that can be said out loud rather than accepted in silence. */
    for( int i = 0; i < symbols->carrier_count; i++ )
    {
        if( symbols->carriers[i].varp != varp )
            continue;
        if( reads_only )
            symbols->carriers[i].read_exempt = 1;
        else
            symbols->carriers[i].exempt = 1;
    }
    return 1;
}

static int
load_varp_decl_file(
    struct SSC_Symbols* symbols,
    const char* path)
{
    FILE* file = symbols_fopen(symbols, path);
    char line[512];
    int32_t varp = -1;
    int loaded = 0;

    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
    {
        char* cursor = line;
        char* comment;

        while( *cursor == ' ' || *cursor == '\t' )
            cursor++;
        comment = strstr(cursor, "//");
        if( comment )
            *comment = '\0';
        strip_eol(cursor);

        if( *cursor == '[' )
        {
            char* close = strchr(cursor, ']');
            const struct SSC_Symbol* symbol;

            varp = -1;
            if( !close )
                continue;
            *close = '\0';
            symbol = SSC_SymbolsFind(symbols, cursor + 1, SSC_SYM_VARP);
            varp = symbol ? symbol->value : -1;
            continue;
        }
        /* `wholewrite=default` (content/content_value.h) is an unstated
         * licence -- none. The `allow` test below would refuse it anyway; the
         * marker test is here so this reader classifies the line the same way
         * the server's `load_varp_config` does. */
        {
            char* equals = strchr(cursor, '=');
            size_t prefix = equals ? (size_t)(equals - cursor) + 1 : 0;

            if( equals && ContentValue_IsMarker(ContentValue_LineMarker(cursor, prefix)) )
                continue;
        }
        if( varp >= 0 && strncmp(cursor, "wholewrite=", 11) == 0 &&
            strcmp(cursor + 11, "allow") == 0 )
            loaded += exempt_varp(symbols, varp, 0);
        else if( varp >= 0 && strncmp(cursor, "wholeread=", 10) == 0 &&
                 strcmp(cursor + 10, "allow") == 0 )
            loaded += exempt_varp(symbols, varp, 1);
    }
    fclose(file);
    return loaded;
}

int
SSC_SymbolsLoadVarpDecls(
    struct SSC_Symbols* symbols,
    const char* dir)
{
    DIR* handle = symbols_opendir(symbols, dir);
    struct dirent* entry;
    int loaded = 0;

    if( !handle )
        return 0;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        int is_dir;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        is_dir = symbols_entry_is_dir(symbols, entry, path);
        if( is_dir < 0 )
            continue;
        if( is_dir )
        {
            if( !ssc_revision_dir(path) )
                loaded += SSC_SymbolsLoadVarpDecls(symbols, path);
        }
        else if( has_suffix(entry->d_name, ".varp") )
            loaded += load_varp_decl_file(symbols, path);
    }
    closedir(handle);
    return loaded;
}

/* ------------------------------------------------------------------ */
/* Built-in enumerations                                               */
/* ------------------------------------------------------------------ */

/*
 * A few argument types are language-level enumerations with no `.pack` file:
 * content writes `npc_setmode(wander)` with no sigil and no symbol table entry.
 * Those names have to come from somewhere, so they are seeded here.
 *
 * Only npc_mode is seeded, because it is the only one whose values are
 * recoverable from the reference tree (engine/src/engine/entity/NpcMode.ts).
 * `stat`, `npc_stat` and `locshape` are also bare-name enumerations, and their
 * value lists are not in the checkout — deliberately NOT guessed. A wrong stat
 * id compiles cleanly and silently reads the wrong skill, which is worse than
 * the compile error content gets today.
 */
void
SSC_SymbolsSeedBuiltins(struct SSC_Symbols* symbols)
{
    static const struct
    {
        const char* name;
        int32_t value;
    } k_npc_mode[] = {
        { "null",            -1 },
        { "none",            0  },
        { "wander",          1  },
        { "patrol",          2  },
        { "playerescape",    3  },
        { "playerfollow",    4  },
        { "playerface",      5  },
        { "playerfaceclose", 6  },
        { "opplayer1",       7  },
        { "opplayer2",       8  },
        { "opplayer3",       9  },
        { "opplayer4",       10 },
        { "opplayer5",       11 },
        { "applayer1",       12 },
        { "applayer2",       13 },
        { "applayer3",       14 },
        { "applayer4",       15 },
        { "applayer5",       16 },
        { "oploc1",          17 },
        { "oploc2",          18 },
        { "oploc3",          19 },
        { "oploc4",          20 },
        { "oploc5",          21 },
        { "aploc1",          22 },
        { "aploc2",          23 },
        { "aploc3",          24 },
        { "aploc4",          25 },
        { "aploc5",          26 },
        { "opobj1",          27 },
        { "opobj2",          28 },
        { "opobj3",          29 },
        { "opobj4",          30 },
        { "opobj5",          31 },
        { "apobj1",          32 },
        { "apobj2",          33 },
        { "apobj3",          34 },
        { "apobj4",          35 },
        { "apobj5",          36 },
        { "opnpc1",          37 },
        { "opnpc2",          38 },
        { "opnpc3",          39 },
        { "opnpc4",          40 },
        { "opnpc5",          41 },
        { "apnpc1",          42 },
        { "apnpc2",          43 },
        { "apnpc3",          44 },
        { "apnpc4",          45 },
        { "apnpc5",          46 },
    };
    size_t i;

    /* RuneScript's locshape names, in the order the cache's loc `shape` field
     * uses. Cross-checked against RSCACHE_LOC_SHAPE_* in
     * 3rd/rscache/src/datatypes/dat2_config_loc.h — the same 0..22 numbering
     * the collision map already relies on. */
    static const char* const k_locshape[] = {
        "wall_straight",
        "wall_diagonalcorner",
        "wall_l",
        "wall_squarecorner",
        "walldecor_straight_nooffset",
        "walldecor_straight_offset",
        "walldecor_diagonal_offset",
        "walldecor_diagonal_nooffset",
        "walldecor_diagonal_both",
        "wall_diagonal",
        "centrepiece_straight",
        "centrepiece_diagonal",
        "roof_straight",
        "roof_diagonal_with_roofedge",
        "roof_diagonal",
        "roof_l_concave",
        "roof_l_convex",
        "roof_flat",
        "roofedge_straight",
        "roofedge_diagonalcorner",
        "roofedge_l",
        "roofedge_squarecorner",
        "grounddecor",
    };

    /* ScriptVarType char codes. A `type`-typed argument is the type itself:
     * `enum(int, string, my_enum, $key)` passes 105 and 115. Values are the
     * char codes from ScriptVarType.getTypeChar in the reference. */
    static const struct
    {
        const char* name;
        int32_t value;
    } k_types[] = {
        { "int",        105 },
        { "string",     115 },
        { "enum",       103 },
        { "obj",        111 },
        { "loc",        108 },
        { "component",  73  },
        { "namedobj",   79  },
        { "struct",     74  },
        { "boolean",    49  },
        { "coord",      99  },
        { "category",   121 },
        { "spotanim",   116 },
        { "npc",        110 },
        { "inv",        118 },
        { "synth",      80  },
        { "seq",        65  },
        { "stat",       83  },
        { "varp",       86  },
        { "player_uid", 112 },
        { "npc_uid",    78  },
        { "interface",  97  },
        { "npc_stat",   254 },
        { "idkit",      75  },
        { "dbrow",      208 },
        { "midi",       77  },
        { "autoint",    255 },
    };

    /* `null` already means -1 in the expression parser, so seeding it here is
     * harmless duplication rather than a conflict. */
    for( i = 0; i < sizeof(k_npc_mode) / sizeof(k_npc_mode[0]); i++ )
    {
        if( !SSC_SymbolsFind(symbols, k_npc_mode[i].name, SSC_SYM_UNKNOWN) )
            SSC_SymbolsAdd(
                symbols, k_npc_mode[i].name, k_npc_mode[i].value, SSC_SYM_NPC_MODE, NULL);
    }
    for( i = 0; i < sizeof(k_locshape) / sizeof(k_locshape[0]); i++ )
    {
        if( !SSC_SymbolsFind(symbols, k_locshape[i], SSC_SYM_UNKNOWN) )
            SSC_SymbolsAdd(symbols, k_locshape[i], (int32_t)i, SSC_SYM_LOCSHAPE, NULL);
    }
    /*
     * Type names are seeded per KIND, not per name.
     *
     * The `SSC_SYM_UNKNOWN` guard the other seed loops use matches any kind, and
     * for a type name that is also a pack symbol that means the type is never
     * registered at all. `inv` is exactly that collision: the backpack container
     * is *named* `inv` (pack/inv.pack), so `SSC_SYM_INV` claimed the name and
     * the `inv` TYPE never existed — which made `(inv $x)` in a header record
     * its param type as `int` (parse_header_lists' "a type the symbol table does
     * not know is int" fallback). Nothing in a compiled script noticed, because
     * an inv rides the int stack either way; what it broke is the one consumer
     * that reads `param_types` back, `ToriRSServer_ScriptsRunDebugproc`, which then
     * ran `strtol("collection_transmit")` and passed container 0.
     *
     * Lookups are kind-specific (SSC_SymbolsFind walks every entry with the
     * name and takes the first of the requested kind), so both entries can
     * coexist: `inv` as a value still resolves to the container.
     */
    for( i = 0; i < sizeof(k_types) / sizeof(k_types[0]); i++ )
    {
        if( !SSC_SymbolsFind(symbols, k_types[i].name, SSC_SYM_TYPE) )
            SSC_SymbolsAdd(symbols, k_types[i].name, k_types[i].value, SSC_SYM_TYPE, NULL);
    }
}

static uint64_t
symbol_digest(uint64_t h, const struct SSC_Symbol* symbol)
{
    /* null-sentinel: NULL hashes as its own value */
    if( !symbol )
        return ssc_hash_u64(h, 0x6e6f6e65ull);
    h = ssc_hash_u64(h, (uint64_t)(uint32_t)symbol->value);
    h = ssc_hash_u64(h, (uint64_t)symbol->kind);
    return ssc_hash_str(h, symbol->text);
}

uint64_t
SSC_SymbolsQueryDigest(
    struct SSC_Symbols* symbols,
    int query,
    const char* name,
    int32_t arg)
{
    SSC_QueryObserver observe;
    uint64_t h = ssc_hash_u64(SSC_HASH_SEED, (uint64_t)query);

    assert(symbols);
    assert(name);
    /* Asked again on the build's behalf, not the compile's: not a dependency. */
    observe = symbols->observe;
    symbols->observe = NULL;
    switch( query )
    {
    case SSC_QUERY_FIND:
        h = symbol_digest(h, find_symbol(symbols, name, (enum SSC_SymbolKind)arg, 1));
        break;
    case SSC_QUERY_VALUE:
        h = symbol_digest(h, find_symbol(symbols, name, SSC_SYM_UNKNOWN, 0));
        break;
    case SSC_QUERY_KINDS:
    {
        const struct SSC_Symbol* kinds[SSC_SYM_KIND_COUNT];
        int count = SSC_SymbolsValueKinds(symbols, name, kinds, SSC_SYM_KIND_COUNT);

        h = ssc_hash_u64(h, (uint64_t)count);
        for( int i = 0; i < count && i < SSC_SYM_KIND_COUNT; i++ )
            h = symbol_digest(h, kinds[i]);
        break;
    }
    case SSC_QUERY_CARRIER:
    {
        const struct SSC_VarpCarrier* carrier = SSC_SymbolsCarrier(symbols, arg);

        if( !carrier )
        {
            h = ssc_hash_u64(h, 0x6e6f6e65ull);
            break;
        }
        h = ssc_hash_u64(h, (uint64_t)carrier->bits);
        h = ssc_hash_u64(h, (uint64_t)carrier->exempt);
        h = ssc_hash_u64(h, (uint64_t)carrier->read_exempt);
        h = ssc_hash_u64(h, (uint64_t)carrier->sample_count);
        for( int i = 0; i < carrier->sample_count; i++ )
        {
            h = ssc_hash_str(h, carrier->sample[i]);
            h = ssc_hash_u64(h, (uint64_t)carrier->sample_start[i]);
            h = ssc_hash_u64(h, (uint64_t)carrier->sample_end[i]);
        }
        break;
    }
    case SSC_QUERY_VARBIT_WIDTH:
        h = ssc_hash_u64(h, (uint64_t)SSC_SymbolsVarbitWidth(symbols, arg));
        break;
    default:
        assert(!"SSC_SymbolsQueryDigest: not a symbol-table query");
    }
    symbols->observe = observe;
    return h;
}
