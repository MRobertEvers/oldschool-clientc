p='cp_pack.c'; s=open(p,encoding='utf-8').read()
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(a[:100],s.count(a))
    s=s.replace(a,b)
def cut(a,b,new=''):
    global s
    i=s.index(a); j=s.index(b,i); s=s[:i]+new+s[j:]
# walk_content
rep('''    char listdir[1200];
    char configs[1200];
    char why[1400];
    size_t root_length;

    assert(ctx);
    /* The tree''','''    char listdir[1200];
    char why[1400];

    assert(ctx);
    /* The tree''')
rep('''    cp_tree_dir(configs, sizeof(configs), ctx->srcdir, "configs");
    root_length = strlen(ctx->srcdir);
    assert(strncmp(configs, ctx->srcdir, root_length) == 0 && configs[root_length] == '/');
    if( !cp_walk_listed(&ctx->walk, ctx->srcdir, listdir, configs + root_length + 1, why, sizeof(why)) )''','''    if( !cp_walk_listed(&ctx->walk, ctx->srcdir, listdir, why, sizeof(why)) )''')
rep('''    cp_merge_organized_set(ctx->walk.organized_mask);
    return 1;''','''    return 1;''')
# dir_real is the client roots' alone
cut('/* The real path of the folder holding `path`. */','/* ---- the server pack -----')
# record_is_client
cut('''/**
 * The gate the packer used before membership existed''','''/**
 * One namespace's routing evidence''')
# routing struct counters
rep('''    int client_by_rank0;
''','')
rep('''    /* the substrate clause held against provenance — §8.2 asks for both */
    int rank0_not_in_cache;
    int rank0_nameless;
    int rank1_in_cache;
''','')
# membership
cut('''/**
 * Does this entity belong in the client cache?
 *
 * Named, substrate''','''/**
 * May this entity have a band written for it?''','''/**
 * Is `rec` a record of the client cache? The ONE answer, from id tables and
 * the cache, never from where the record's file lives:
 *   - the world's id table pins it (`names.client_ours`: our own client
 *     records);
 *   - the revision's cache holds its id: the base cache when one is open, else
 *     pack/<rev>/client.crcs, the ids `cachepack unpack` found in it.
 * A tree that says neither (no base cache, no client.crcs: a fixture packed
 * from text) packs every record it has an id for. The type's `[default]`
 * block is no record. `*out_id` is the record's id, -1 for a name the tables
 * do not have.
 */
static int
client_member(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_Routing* routing,
    const struct CP_MergedRecord* rec,
    int* out_id)
{
    int held;

    *out_id = cp_name_find(ctx, type_id, rec->debugname);
    if( record_is_defaults_block(rec) )
        return 0;
    if( lc_pack_find(&ctx->names.client_ours[type_id], rec->debugname) >= 0 )
        return 1;
    if( *out_id < 0 )
        return 0;
    if( routing->base_open )
        return cp_group_find_id(&routing->base, *out_id) >= 0;
    held = cp_client_crcs_has(ctx, type_id, *out_id);
    return held != 0;
}

/**
 * Does this entity belong in the client cache (client_member), or is it a
 * server record of ours -- which the name ledger or the server's membership
 * must then claim?
 */
static int
routing_client_member(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct RSCache_Register* fields,
    struct CP_Routing* routing,
    const struct CP_MergedRecord* rec,
    int* errors)
{
    const struct CP_Type* type = cp_type(type_id);
    int id = -1;

    if( record_is_defaults_block(rec) )
        return 0;
    if( client_member(ctx, type_id, routing, rec, &id) )
    {
        if( lc_pack_find(&ctx->names.client_ours[type_id], rec->debugname) >= 0 )
            routing->client_by_name++;
        else
            routing->client_by_substrate++;
        return 1;
    }
    if( cp_membership_has(&routing->server, rec->debugname) )
    {
        /* §2 cell (b): a server-only entity carrying a client field. Counted and
         * named, never fatal — this is what `records = server` has always done,
         * one entity at a time instead of one type at a time. */
        routing->server_only++;
        if( record_states_client_field(fields, rec) )
            routing->cell_b++;
        return 0;
    }
    if( cp_name_find_alloc(ctx, type_id, rec->debugname) >= 0 )
    {
        /* The allocation ledger claims it: an id past the cache's, the
         * server's. The allocation is the membership. */
        routing->server_by_alloc++;
        routing->server_only++;
        return 0;
    }
    if( routing->base_open )
    {
        /* §2 cell (c): nothing claims it. The default still routes it, so the
         * cache does not move while the tree is being corrected — but the tree is
         * wrong until a file names it, and the exit status says so. */
        if( id < 0 )
            cp_warn(ctx, &routing->cell_c,
                    "%s [%s] is named by neither %s.client nor %s.server and "
                    "configs/<rev>/all.%s.compack gives it no id — nothing can claim it",
                    type->name, rec->debugname, type->name, type->name, type->name);
        else
            cp_warn(ctx, &routing->cell_c,
                    "%s [%s] is named by neither %s.client nor %s.server, and the "
                    "base cache does not hold %s %d — nothing claims this record",
                    type->name, rec->debugname, type->name, type->name, type->name, id);
        (*errors)++;
    }
    if( fields->records_client )
    {
        routing->client_by_default++;
        return 1;
    }
    routing->server_only++;
    return 0;
}

''')
s=s.replace('''/**
 * Does the base cache already hold this record? -1 when nothing looked.''','''/* @@RIBC@@
 * Does the base cache already hold this record? -1 when nothing looked.''')
cut('/* @@RIBC@@','''/**
 * Does this record state a field declared for the client?''')
rep('''    if( routing->client_by_name || routing->client_by_substrate || routing->client_by_rank0 )
        printf("  %-11s   client: %d pinned in %s.names, %d because the base cache holds "
               "them, %d because rank 0 states them\\n",
               type->name, routing->client_by_name, type->name, routing->client_by_substrate,
               routing->client_by_rank0);''','''    if( routing->client_by_name || routing->client_by_substrate )
        printf("  %-11s   client: %d pinned in %s.names, %d because the cache holds them\\n",
               type->name, routing->client_by_name, type->name, routing->client_by_substrate);''')
cut('''    if( routing->rank0_not_in_cache )''','''}

/* ---- defaults -''')
rep('''               "reached the client through the gate membership replaced (rank 0, or "
               "`records = %s`%s)\\n",''','''               "reached the client through the gate membership replaced (`records = %s`%s)\\n",''')
# params_defaults_check
rep('''        if( rec->revision )
            continue;
        raw = key_line_value(rec, "default");''','''        {
            /* A param the cache holds is the cache's data, not the tree's. */
            int id = cp_name_find(ctx, CP_TYPE_PARAM, rec->debugname);

            if( id >= 0 && cp_client_crcs_has(ctx, CP_TYPE_PARAM, id) == 1 )
                continue;
        }
        raw = key_line_value(rec, "default");''')
rep('''            (rec->revision || record_is_defaults_block(rec) ||''','''            (record_is_defaults_block(rec) ||''')
# merge loops
rep('''        struct CP_ConfigFile layer;
        int revision = cp_walk_revision(&ctx->walk, found[i]);
''','''        struct CP_ConfigFile layer;
''')
rep('''        /* The revision's records are the cache's, written whole: every block
         * states every key, so nothing can hide a dropped field. */
        if( revision )
        {
            for( int b = 0; b < layer.count; b++ )
            {
                if( !cp_keys_check_config_full(ctx, type, cp_ctx_fields(ctx, type_id),
                                               &layer.configs[b], layer.configs[b].debugname) )
                    ok = 0;
            }
        }''','''        /* A record the revision's cache holds is written whole: its block states
         * every key, so nothing can hide a dropped field. */
        for( int b = 0; b < layer.count; b++ )
        {
            int id = cp_name_find(ctx, type_id, layer.configs[b].debugname);

            if( id < 0 || cp_client_crcs_has(ctx, type_id, id) != 1 )
                continue;
            if( !cp_keys_check_config_full(ctx, type, cp_ctx_fields(ctx, type_id),
                                           &layer.configs[b], layer.configs[b].debugname) )
                ok = 0;
        }''')
rep('''            ok = cp_merge_add(&merged, &layer, revision, found[i]);''','''            ok = cp_merge_add(&merged, &layer, found[i]);''')
rep('''cp_merge_add(&merged, &layer, cp_walk_revision(&ctx->walk, found[f]), found[f])''','''cp_merge_add(&merged, &layer, found[f])''',2)
# view modes
cut('''    /* A labelled revision's record on its pure client: as the cache stated it''','''};

/*
 * The record as an encoder is handed it.''')
rep('''        if( !field && strcmp(line.key, "param") == 0 &&
            (project == CP_VIEW_AS_WRITTEN ||
             (project == CP_VIEW_REVISION && register_full_rows(fields))) )''','''        if( !field && strcmp(line.key, "param") == 0 && project == CP_VIEW_AS_WRITTEN )''')
i=s.index('register_full_rows(const struct RSCache_Register* fields)'); i=s.rindex('static int',0,i); j=s.index('\n}\n',i)+3; s=s[:i]+s[j:].lstrip('\n')
# pure view functions
cut('''/*
 * A labelled revision's record on its pure client, finished''','''/**
 * Write the name tables of the namespaces the cache has no table for.''',open('NEWVIEW.c',encoding='utf-8').read())
# the pure set
cut('''    /*
     * A pure client (`[sources] client = pure`, CP_Ctx.client_pure), two kinds''','''    /* One buffer for every record. 64 KB''','''    /*
     * A pure client (`[sources] client = pure`, CP_Ctx.client_pure): every
     * record the listed files state that the client holds (client_member),
     * each encoded from what its block states (client_view_finish), whatever
     * file states it. A record of the revision keeps the cache's order and, on
     * the labelled revision's own build, only what the cache states.
     */
    int labelled = ctx->client_pure && ctx_labelled(ctx);
    int pure_skipped = 0;

''')
rep('''    /* A pure client: the revision's records (from `merged`) first, in their
     * order, then the world's (from `pure`). Otherwise `merged` alone. */
    int total = ctx->client_pure ? merged.count + pure.count : merged.count;

''','')
rep('''    for( int i = 0; i < total; i++ )
    {
        const struct CP_MergedRecord* rec =
            i < merged.count ? &merged.records[i] : &pure.records[i - merged.count];
        int revision = ctx->client_pure && i < merged.count;
        struct CP_ClientView view;''','''    for( int i = 0; i < merged.count; i++ )
    {
        const struct CP_MergedRecord* rec = &merged.records[i];
        struct CP_ClientView view;''')
cut('''        if( revision )
        {
            /* The revision's records: what a file''','''        else if( !routing_client_member(ctx, type_id, &fields, &routing, rec,''','''        if( ctx->client_pure )
        {
            if( record_is_defaults_block(rec) )
            {
                pure_skipped++;
                continue;
            }
            if( !client_member(ctx, type_id, &routing, rec, &id) )
                continue;
        }
''')
rep('''                               revision ? CP_VIEW_REVISION : ctx->client_pure ? CP_VIEW_AS_WRITTEN
                                                                             : CP_VIEW_PROJECTED,''','''                               ctx->client_pure ? CP_VIEW_AS_WRITTEN : CP_VIEW_PROJECTED,''')
rep('''        if( revision && !pure_revision_view(ctx, type_id, id, rec, &view) )
        {''','''        if( ctx->client_pure &&
            !client_view_finish(ctx, type, type_id, id, &fields, rec, &view, labelled) )
        {''')
rep('''        /* Every key the client record has is stated, from whichever layer. A new
         * record (rank 1 only) has no rank 0 to inherit from, so this is where
         * one that left a key out is refused. */''','''        /* Every key the client record has is stated: one that left a key out is
         * refused here. */''')
rep('''        size = type->pack(ctx, id, &view.config, buffer, 64 * 1024);
        client_view_free(&view);
        if( size == 0 )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to encode\\n", type->name, rec->debugname);
            stats->failed++;
            continue;
        }
        /* In the order the cache it was unpacked from stored it (cp_order.h),
         * and for a revision's record only what the cache stated. */
        size = cp_order_apply(ctx, type_id, id, buffer, size, 64 * 1024, revision);''','''        size = type->pack(ctx, id, &view.config, buffer, 64 * 1024);
        if( size == 0 )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to encode\\n", type->name, rec->debugname);
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        if( labelled && !unstated_refused(ctx, type, type_id, id, rec, &view, buffer, size) )
        {
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        client_view_free(&view);
        /* In the order the cache it was unpacked from stored it (cp_order.h);
         * a key its row does not name (a world's change) after the others. */
        size = cp_order_apply(ctx, type_id, id, buffer, size, 64 * 1024, labelled);''')
rep('''        if( revision )
            revision_count++;
''','')
rep('''    cp_merge_free(&pure);
    if( pure_skipped )''','''    if( pure_skipped )''')
s=s.replace('''    if( stats->world_records )
        printf("  %-11s   pure client: %d of the world's own record(s)\\n", type->name,
               stats->world_records);
''','')
s=s.replace('''    /** `client = pure <root>...`: the world's own records on the pure client. */
    int world_records;
''','')
open(p,'w',encoding='utf-8').write(s)
