/* A copy of src/replay/replay_digest.c (v3), made on 2026-12-30 and split by module: the values are
 * v3's, bit for bit. v3 may change its own; this one must then follow, or the two clients are
 * measured with two yardsticks. The reference build compares both at every tick
 * (v3_every_tick.patch). */
#include "digest.h"

#include "game/rs_entity_sync.h"
#include "game/rs_player_stats.h"
#include "game/rs_rebuild_region.h"
#include "inv/inv_manager.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/gameproto_revisions.h"
#include "ui/uitree.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <assert.h>
#include <string.h>

#define FNV_OFFSET 0xcbf29ce484222325ull
#define FNV_PRIME 0x100000001b3ull

static uint64_t
fnv_bytes(
    uint64_t h,
    void const* data,
    size_t len)
{
    unsigned char const* p = data;

    for( size_t i = 0; i < len; i++ )
    {
        h ^= p[i];
        h *= FNV_PRIME;
    }
    return h;
}

static uint64_t
fnv_int(
    uint64_t h,
    int64_t v)
{
    return fnv_bytes(h, &v, sizeof(v));
}

static uint64_t
fnv_str(
    uint64_t h,
    char const* s)
{
    /* NULL and "" differ: a component with no text is not one blanked. */
    /* null-sentinel: NULL hashes as its own value */
    if( !s )
        return fnv_int(h, -1);
    return fnv_bytes(fnv_int(h, (int64_t)strlen(s)), s, strlen(s));
}

/* An item's hash spread over 64 bits, so a sum of them is an order-free set
 * hash in which two different items do not cancel. */
static uint64_t
scramble_hash(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

/* A text in a dump is one line of it. */
static void
dump_text(
    FILE* dump,
    char const* text)
{
    /* null-sentinel: a text that was never set */
    if( !text )
    {
        fputs("(null)", dump);
        return;
    }
    for( ; *text; text++ )
        fputc((unsigned char)*text < ' ' ? '~' : *text, dump);
}

uint64_t
Digest_Varps(
    struct VarPManager const* v,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;

    assert(v);
    h = fnv_int(h, v->varp_count);
    if( v->var )
        h = fnv_bytes(h, v->var, (size_t)v->varp_count * sizeof(v->var[0]));
    if( v->var_serv )
        h = fnv_bytes(h, v->var_serv, (size_t)v->varp_count * sizeof(v->var_serv[0]));
    for( int i = 0; dump && v->var && v->var_serv && i < v->varp_count; i++ )
        if( v->var[i] || v->var_serv[i] )
            fprintf(
                dump,
                "varp %d %d server %d\n",
                VarPManager_IdAtSlot(v, i),
                v->var[i],
                v->var_serv[i]);
    h = fnv_int(h, v->var_long_count);
    for( int i = 0; i < v->var_long_count; i++ )
    {
        if( !v->var_long_set || !v->var_long_set[i] )
            continue;
        h = fnv_int(h, i);
        h = fnv_int(h, v->var_long[i]);
        h = fnv_int(h, v->var_long_serv ? v->var_long_serv[i] : 0);
        if( dump )
            fprintf(
                dump,
                "varplong %d %lld server %lld\n",
                VarPManager_IdAtSlot(v, i),
                (long long)v->var_long[i],
                (long long)(v->var_long_serv ? v->var_long_serv[i] : 0));
    }
    return h;
}

uint64_t
Digest_VarpsServer(
    struct VarPManager const* v,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;

    assert(v);
    /* Those that are not 0: v3 also marks a long one that a script only read. */
    for( int i = 0; v->var_serv && i < v->varp_count; i++ )
        if( v->var_serv[i] )
        {
            h = fnv_int(fnv_int(h, i), v->var_serv[i]);
            if( dump )
                fprintf(dump, "varserv %d %d\n", VarPManager_IdAtSlot(v, i), v->var_serv[i]);
        }
    for( int i = 0; v->var_long_serv && i < v->var_long_count; i++ )
        if( v->var_long_serv[i] )
        {
            h = fnv_int(fnv_int(h, -1 - i), v->var_long_serv[i]);
            if( dump )
                fprintf(
                    dump,
                    "varserv %d %lld\n",
                    VarPManager_IdAtSlot(v, i),
                    (long long)v->var_long_serv[i]);
        }
    return h;
}

uint64_t
Digest_Invs(
    struct InvManager const* m,
    FILE* dump)
{
    uint64_t sum = 0;

    assert(m);
    for( int c = 0; c < m->container_count; c++ )
    {
        struct InvContainer const* inv = &m->containers[c];
        uint64_t h = fnv_int(FNV_OFFSET, inv->inv_id);

        h = fnv_int(h, inv->slot_count);
        if( dump )
            fprintf(dump, "inv %d size %d\n", inv->inv_id, inv->slot_count);
        for( int s = 0; s < inv->slot_count && inv->slots; s++ )
        {
            h = fnv_int(h, inv->slots[s].obj_id);
            h = fnv_int(h, inv->slots[s].obj_count);
            if( dump )
                fprintf(
                    dump,
                    "inv %d slot %d obj %d x%d\n",
                    inv->inv_id,
                    s,
                    inv->slots[s].obj_id,
                    inv->slots[s].obj_count);
        }
        sum += scramble_hash(h);
    }
    return sum;
}

uint64_t
Digest_Stats(
    struct RS_PlayerStats const* s,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;

    assert(s);
    h = fnv_bytes(h, s->base_level, sizeof(s->base_level));
    h = fnv_bytes(h, s->current_level, sizeof(s->current_level));
    h = fnv_bytes(h, s->xp, sizeof(s->xp));
    for( int i = 0; dump && i < RS_PLAYER_STATS_SKILL_COUNT; i++ )
        fprintf(
            dump,
            "stat %d base %d now %d xp %d\n",
            i,
            s->base_level[i],
            s->current_level[i],
            s->xp[i]);
    return h;
}

uint64_t
Digest_Cs2(
    struct VarCManager const* v,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;

    assert(v);
    h = fnv_int(h, v->int_count);
    if( v->ints )
        h = fnv_bytes(h, v->ints, (size_t)v->int_count * sizeof(v->ints[0]));
    for( int i = 0; dump && v->ints && i < v->int_count; i++ )
        fprintf(dump, "varc %d %d\n", i, v->ints[i]);
    h = fnv_int(h, v->string_count);
    for( int i = 0; i < v->string_count && v->strings; i++ )
    {
        h = fnv_str(h, v->strings[i] ? v->strings[i] : "");
        if( dump && v->strings[i] && v->strings[i][0] )
        {
            fprintf(dump, "varcstr %d ", i);
            dump_text(dump, v->strings[i]);
            fputc('\n', dump);
        }
    }
    h = fnv_int(h, v->long_count);
    for( int i = 0; i < v->long_count; i++ )
    {
        if( !v->long_set || !v->long_set[i] )
            continue;
        h = fnv_int(h, i);
        h = fnv_int(h, v->longs[i]);
        if( dump )
            fprintf(dump, "varclong %d %lld\n", i, (long long)v->longs[i]);
    }
    return h;
}

/* Where a node is: a component's id, or for a node that a script made its parent's place and its
 * index there. Its own id would only count what was made before it, headbars and labels too. */
static uint64_t
hash_node_place(
    struct UITree const* t,
    uint32_t i)
{
    int const parent = UITree_CompParent(t, i);

    if( !UITree_CompDynamic(t, i) || parent < 0 || (uint32_t)parent >= t->component_count )
        return (uint64_t)(int64_t)UITree_CompComponentId(t, i);
    return scramble_hash(
        fnv_int(hash_node_place(t, (uint32_t)parent), UITree_CompDynamicChildIndex(t, i)));
}

static void
dump_node_place(
    struct UITree const* t,
    uint32_t i,
    FILE* dump)
{
    int const parent = UITree_CompParent(t, i);

    if( UITree_CompDynamic(t, i) && parent >= 0 && (uint32_t)parent < t->component_count )
    {
        dump_node_place(t, (uint32_t)parent, dump);
        fprintf(dump, "[%d]", UITree_CompDynamicChildIndex(t, i));
    }
    else
        fprintf(
            dump,
            "%d:%d",
            UITree_CompComponentId(t, i) >> 16,
            UITree_CompComponentId(t, i) & 0xffff);
}

/* Nobody has it open: it hangs under a root that is mount-hidden. */
static bool
is_not_open(
    struct UITree const* t,
    uint32_t i)
{
    while( UITree_CompParent(t, i) >= 0 && (uint32_t)UITree_CompParent(t, i) < t->component_count )
        i = (uint32_t)UITree_CompParent(t, i);
    return UITree_CompMountHidden(t, i);
}

/* The slots, but those of an interface that is not open itself, or not there. */
static uint64_t
hash_open_slots(
    struct UITree const* t,
    FILE* dump)
{
    uint64_t sum = 0;

    for( int i = 0; i < t->interface_parent_count; i++ )
    {
        struct UITreeInterfaceParent const* const at = &t->interface_parents[i];
        int32_t const slot = UITree_FindByComponentId(t, at->container_uid);

        if( slot < 0 || is_not_open(t, (uint32_t)slot) )
            continue;
        sum += scramble_hash(
            fnv_int(fnv_int(fnv_int(FNV_OFFSET, at->container_uid), at->group_id), at->type));
        if( dump )
            fprintf(
                dump,
                "uiopen %d:%d interface=%d type=%d\n",
                at->container_uid >> 16,
                at->container_uid & 0xffff,
                at->group_id,
                at->type);
    }
    return sum;
}

static void
dump_component(
    struct UITree const* t,
    uint32_t i,
    int parent_id,
    uint64_t h,
    bool shut,
    FILE* dump)
{
    fputs(shut ? "uishut " : "ui ", dump);
    dump_node_place(t, i, dump);
    if( !UITree_CompDynamic(t, i) )
        fprintf(dump, " parent=%d:%d", parent_id >> 16, parent_id & 0xffff);
    fprintf(
        dump,
        " type=%d hide=%d mh=%d trans=%d col=%d fill=%d pos=%d,%d,%d,%d modes=%d,%d,%d,%d "
        "item=%d,%d scroll=%d,%d",
        (int)UITree_CompType(t, i),
        UITree_CompHide(t, i),
        UITree_CompMountHidden(t, i),
        UITree_CompTrans(t, i),
        UITree_CompColour(t, i),
        UITree_CompFillColour(t, i),
        UITree_CompX(t, i),
        UITree_CompY(t, i),
        UITree_CompWidth(t, i),
        UITree_CompHeight(t, i),
        UITree_CompXMode(t, i),
        UITree_CompYMode(t, i),
        UITree_CompWidthMode(t, i),
        UITree_CompHeightMode(t, i),
        UITree_CompItemId(t, i),
        UITree_CompItemCount(t, i),
        UITree_CompScrollX(t, i),
        UITree_CompScrollY(t, i));
    if( UITree_CompType(t, i) == UIELEM_RS_MODEL )
        fprintf(
            dump,
            " model=%d,%d zoom=%d angle=%d,%d,%d seq=%d",
            UITree_CompRsModel(t, i)->gamecache_model_id,
            UITree_CompRsModel(t, i)->active_model_id,
            UITree_CompRsModel(t, i)->zoom,
            UITree_CompRsModel(t, i)->xan,
            UITree_CompRsModel(t, i)->yan,
            UITree_CompRsModel(t, i)->zan,
            UITree_CompRsModel(t, i)->anim_seq_id);
    else if( UITree_CompType(t, i) == UIELEM_RS_RECT )
        fprintf(
            dump, " rect=%d,%d", UITree_CompRsRect(t, i)->color, UITree_CompRsRect(t, i)->filled);
    fputs(" text=", dump);
    dump_text(dump, UITree_CompDataText(t, i));
    if( UITree_CompType(t, i) == UIELEM_RS_TEXT )
    {
        fprintf(
            dump,
            " font=%d,%d rstext=",
            UITree_CompRsText(t, i)->font_id,
            UITree_CompRsText(t, i)->color);
        dump_text(dump, UITree_CompRsText(t, i)->text);
    }
    fprintf(dump, " hash=%016llx\n", (unsigned long long)h);
}

/* What the server and the scripts set of one node. `parent`: how its parent is named. */
static uint64_t
hash_component(
    struct UITree const* tree,
    uint32_t i,
    int64_t parent)
{
    uint64_t h;

    /* A dynamic node's id is handed out as it is created, so it counts
     * the creations before it; the node is its parent's child at an
     * index. */
    h = fnv_int(FNV_OFFSET, UITree_CompDynamic(tree, i) ? -1 : UITree_CompComponentId(tree, i));
    h = fnv_int(h, UITree_CompDynamic(tree, i) ? UITree_CompDynamicChildIndex(tree, i) : -1);
    h = fnv_int(h, parent);
    h = fnv_int(h, UITree_CompType(tree, i));
    h = fnv_int(h, UITree_CompHide(tree, i));
    h = fnv_int(h, UITree_CompMountHidden(tree, i));
    h = fnv_int(h, UITree_CompTrans(tree, i));
    h = fnv_int(h, UITree_CompColour(tree, i));
    h = fnv_int(h, UITree_CompFillColour(tree, i));
    h = fnv_int(h, UITree_CompX(tree, i));
    h = fnv_int(h, UITree_CompY(tree, i));
    h = fnv_int(h, UITree_CompWidth(tree, i));
    h = fnv_int(h, UITree_CompHeight(tree, i));
    h = fnv_int(h, UITree_CompXMode(tree, i));
    h = fnv_int(h, UITree_CompYMode(tree, i));
    h = fnv_int(h, UITree_CompWidthMode(tree, i));
    h = fnv_int(h, UITree_CompHeightMode(tree, i));
    h = fnv_int(h, UITree_CompItemId(tree, i));
    h = fnv_int(h, UITree_CompItemCount(tree, i));
    h = fnv_int(h, UITree_CompScrollX(tree, i));
    h = fnv_int(h, UITree_CompScrollY(tree, i));
    h = fnv_str(h, UITree_CompDataText(tree, i));
    if( UITree_CompType(tree, i) == UIELEM_RS_TEXT )
    {
        h = fnv_str(h, UITree_CompRsText(tree, i)->text);
        h = fnv_int(h, UITree_CompRsText(tree, i)->font_id);
        h = fnv_int(h, UITree_CompRsText(tree, i)->color);
    }
    else if( UITree_CompType(tree, i) == UIELEM_RS_MODEL )
    {
        h = fnv_int(h, UITree_CompRsModel(tree, i)->gamecache_model_id);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->active_model_id);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->zoom);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->xan);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->yan);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->zan);
        h = fnv_int(h, UITree_CompRsModel(tree, i)->anim_seq_id);
    }
    else if( UITree_CompType(tree, i) == UIELEM_RS_RECT )
    {
        h = fnv_int(h, UITree_CompRsRect(tree, i)->color);
        h = fnv_int(h, UITree_CompRsRect(tree, i)->filled);
    }
    return h;
}

/*
 * The interface tree: every live node, by its id, its parent's id and the
 * properties the server and the scripts set. Left out, as presentation: the
 * resolved layout (abs_*, layout_resolved), scene and atlas handles (where a
 * sprite or an icon happened to be baked), an animation's frame and cycle,
 * drag and hover state, the dirty bits and the node's slot in the array.
 */
uint64_t
Digest_Ui(
    struct UITree const* tree,
    uint64_t* out_places,
    FILE* dump)
{
    uint64_t sum = 0;
    uint64_t places = 0;
    int left_out = 0;

    assert(tree);
    assert(out_places);
    /* tree-walk-exempt: one walk a tick, in a replay that is being compared */
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        uint64_t h;
        int parent_id = -1;
        bool shut;

        if( UITree_CompFreed(tree, i) || UITree_CompComponentId(tree, i) < 0 )
            continue;
        /* Excluded as presentation: a dynamic node under no component (no
         * parent, or a native container with no id) is in no interface. These are the entity
         * overlay's layers (headbars, hitsplats, overhead text), laid out by the emit pass at the
         * entities' projected screen positions (app_entity_overlay_layout):
         * camera and interpolation, rebuilt every drawn frame. */
        if( UITree_CompParent(tree, i) >= 0 &&
            (uint32_t)UITree_CompParent(tree, i) < tree->component_count )
            parent_id = UITree_CompComponentId(tree, UITree_CompParent(tree, i));
        if( UITree_CompDynamic(tree, i) && parent_id < 0 )
            continue;
        /* Likewise anything of interface 0, which no cache interface is: the
         * client's own native nodes and what hangs under them -- the ground
         * item labels (app_ground_items_tick), the overlay layers above --
         * whose ids are handed out as they are made. */
        if( (UITree_CompDynamic(tree, i) ? parent_id : UITree_CompComponentId(tree, i)) >> 16 == 0 )
            continue;
        h = hash_component(tree, i, parent_id);
        sum += scramble_hash(h);
        /* The same, but for a node in a node that a script made. */
        if( parent_id >= 0 && UITree_CompDynamic(tree, (uint32_t)UITree_CompParent(tree, i)) )
            h = hash_component(
                tree, i, (int64_t)hash_node_place(tree, (uint32_t)UITree_CompParent(tree, i)));
        shut = is_not_open(tree, i);
        left_out += shut;
        places += shut ? 0 : scramble_hash(h);
        if( dump )
            dump_component(tree, i, parent_id, h, shut, dump);
    }
    if( dump )
        fprintf(
            dump,
            "uishut: %d nodes of interfaces that are not open are left out of uiplace\n",
            left_out);
    *out_places = places + hash_open_slots(tree, dump);
    return sum;
}

/* --- world ----------------------------------------------------------------- */

uint64_t
Digest_Players(
    struct World const* world,
    struct RS_EntitySync const* es,
    FILE* dump)
{
    uint64_t sum = 0;

    assert(world);
    assert(es);
    for( int i = 0; i < es->registry.count; i++ )
    {
        struct World_EntityRecord const* r = &es->registry.records[i];
        struct WorldEntity_Player const* p;
        uint64_t h;

        if( WORLD_ENTITY_KIND_OF(r->entity_id) != WORLD_ENTITY_KIND_PLAYER )
            continue;
        p = World_EntityPoolGet(&world->entities.player, r->world_index);
        if( !p )
            continue;
        h = fnv_int(FNV_OFFSET, WORLD_ENTITY_INDEX_OF(r->entity_id));
        /* The wire's tile (ABS_XZLEVEL), not the interpolated one. */
        h = fnv_int(h, p->view_placement.has_abs ? p->view_placement.abs_x : -1);
        h = fnv_int(h, p->view_placement.has_abs ? p->view_placement.abs_z : -1);
        h = fnv_int(h, p->grid_position.level);
        h = fnv_bytes(h, p->appearance.slots, sizeof(p->appearance.slots));
        h = fnv_bytes(h, p->appearance.colors, sizeof(p->appearance.colors));
        h = fnv_str(h, World_PlayerName(world, p));
        h = fnv_int(h, p->combat_level);
        h = fnv_int(h, p->gender);
        h = fnv_int(h, p->transmog_npc_id);
        if( dump )
            /* Its name only as a hash: a dump is read by people. */
            fprintf(
                dump,
                "player %d tile %d,%d,%d name %08x combat %d gender %d transmog %d hash=%016llx\n",
                (int)WORLD_ENTITY_INDEX_OF(r->entity_id),
                p->view_placement.has_abs ? p->view_placement.abs_x : -1,
                p->view_placement.has_abs ? p->view_placement.abs_z : -1,
                p->grid_position.level,
                (unsigned)fnv_str(FNV_OFFSET, World_PlayerName(world, p)),
                p->combat_level,
                p->gender,
                p->transmog_npc_id,
                (unsigned long long)h);
        sum += scramble_hash(h);
    }
    if( dump )
        fprintf(dump, "player local %d\n", es->local_pid);
    return fnv_int(sum, es->local_pid);
}

uint64_t
Digest_PlayerTable(
    struct GameProtoRevTable const* rev,
    FILE* dump)
{
    uint64_t h;
    void* buf;
    size_t size;

    assert(rev);
    assert(rev->player_info_state_size);
    assert(rev->player_info_state_save);
    size = rev->player_info_state_size();
    buf = ToriMem_Alloc(ToriMem_Net(), size > 0 ? size : 1);
    assert(buf);
    rev->player_info_state_save(buf);
    h = fnv_bytes(FNV_OFFSET, buf, size);
    /* Its bytes as they are, 32 a line, those that are 0 left out. */
    for( size_t at = 0; dump && at < size; at += 32 )
    {
        size_t const end = at + 32 < size ? at + 32 : size;
        bool empty = true;

        for( size_t i = at; i < end; i++ )
            empty = empty && ((unsigned char const*)buf)[i] == 0;
        if( empty )
            continue;
        fprintf(dump, "ptable %zu ", at);
        for( size_t i = at; i < end; i++ )
            fprintf(dump, "%02x", ((unsigned char const*)buf)[i]);
        fputc('\n', dump);
    }
    ToriMem_Free(ToriMem_Net(), buf);
    return h;
}

uint64_t
Digest_Npcs(
    struct World const* world,
    struct RS_EntitySync const* es,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;
    int base_x;
    int base_z;

    assert(world);
    assert(es);
    base_x = world->_base_tile_x;
    base_z = world->_base_tile_z;
    h = fnv_int(h, es->active_npc_count);
    for( int i = 0; i < es->active_npc_count; i++ )
    {
        int const slot = es->active_npcs[i];
        int world_idx;
        struct WorldEntity_NPC const* n;

        h = fnv_int(h, slot);
        if( slot < 0 || !RS_EntitySync_FindNpc((struct RS_EntitySync*)es, slot, &world_idx, NULL) )
        {
            h = fnv_int(h, -2);
            if( dump )
                fprintf(dump, "npc %d at %d: not in the registry\n", slot, i);
            continue;
        }
        n = World_EntityPoolGet(&world->entities.npc, world_idx);
        if( !n )
        {
            h = fnv_int(h, -3);
            if( dump )
                fprintf(dump, "npc %d at %d: not in the world\n", slot, i);
            continue;
        }
        h = fnv_int(h, n->npc_id);
        h = fnv_int(h, n->base_npc_id);
        /* route[0]: the tile the server last put it on. */
        h = fnv_int(h, base_x + n->pathing.route_x[0]);
        h = fnv_int(h, base_z + n->pathing.route_z[0]);
        h = fnv_int(h, n->grid_position.level);
        if( dump )
            fprintf(
                dump,
                "npc %d at %d type %d base %d tile %d,%d,%d\n",
                slot,
                i,
                n->npc_id,
                n->base_npc_id,
                base_x + n->pathing.route_x[0],
                base_z + n->pathing.route_z[0],
                n->grid_position.level);
    }
    return h;
}

/*
 * The zones as they now stand, not the history that got them there: per
 * (level, x, z, layer), the loc the latest change left against the map's own
 * (the key's oldest record), where they differ; and every ground item.
 */
uint64_t
Digest_Zones(
    struct World const* world,
    FILE* dump)
{
    struct World_EntityPool const* pool;
    uint64_t sum = 0;

    assert(world);
    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const* rec = &world->loc_changes[i];
        struct World_LocChange const* latest = rec;
        int first = 1;
        uint64_t h;

        for( int j = 0; j < i && first; j++ )
        {
            struct World_LocChange const* o = &world->loc_changes[j];

            if( o->level == rec->level && o->layer == rec->layer && o->x == rec->x &&
                o->z == rec->z )
                first = 0;
        }
        if( !first )
            continue;
        for( int k = i + 1; k < world->loc_change_count; k++ )
        {
            struct World_LocChange const* o = &world->loc_changes[k];

            if( o->level == rec->level && o->layer == rec->layer && o->x == rec->x &&
                o->z == rec->z )
                latest = o;
        }
        if( rec->old_type == latest->new_type && rec->old_angle == latest->new_angle &&
            (rec->old_type < 0 || rec->old_shape == latest->new_shape) )
            continue;
        h = fnv_int(FNV_OFFSET, rec->level);
        h = fnv_int(h, world->_base_tile_x + rec->x);
        h = fnv_int(h, world->_base_tile_z + rec->z);
        h = fnv_int(h, rec->layer);
        h = fnv_int(h, latest->new_type);
        h = fnv_int(h, latest->new_type >= 0 ? latest->new_angle : 0);
        h = fnv_int(h, latest->new_type >= 0 ? latest->new_shape : 0);
        if( dump )
            fprintf(
                dump,
                "loc %d,%d,%d layer %d -> %d angle %d shape %d (map %d)\n",
                world->_base_tile_x + rec->x,
                world->_base_tile_z + rec->z,
                rec->level,
                rec->layer,
                latest->new_type,
                latest->new_angle,
                latest->new_shape,
                rec->old_type);
        sum += scramble_hash(h);
    }
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i >= 0; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* s = World_EntityPoolAt(pool, i);
        uint64_t h;

        if( s->editor_preview )
            continue;
        h = fnv_int(FNV_OFFSET + 1, world->_base_tile_x + s->grid_position.x);
        h = fnv_int(h, world->_base_tile_z + s->grid_position.z);
        h = fnv_int(h, s->grid_position.level);
        h = fnv_int(h, s->obj_id);
        h = fnv_int(h, s->count);
        if( dump )
            fprintf(
                dump,
                "obj %d,%d,%d %d x%d\n",
                world->_base_tile_x + s->grid_position.x,
                world->_base_tile_z + s->grid_position.z,
                s->grid_position.level,
                s->obj_id,
                s->count);
        sum += scramble_hash(h);
    }
    return sum;
}

uint64_t
Digest_Scene(
    struct World const* world,
    struct RS_RebuildRegion const* region,
    bool loaded,
    FILE* dump)
{
    uint64_t h = FNV_OFFSET;

    assert(world);
    assert(region);
    h = fnv_int(h, loaded);
    h = fnv_int(h, world->_base_tile_x);
    h = fnv_int(h, world->_base_tile_z);
    h = fnv_int(h, RS_RebuildRegion_CentreX(region));
    h = fnv_int(h, RS_RebuildRegion_CentreZ(region));
    h = fnv_int(h, RS_RebuildRegion_InstanceActive(region));
    if( dump )
        fprintf(
            dump,
            "scene loaded %d base %d,%d centre %d,%d instance %d\n",
            loaded,
            world->_base_tile_x,
            world->_base_tile_z,
            RS_RebuildRegion_CentreX(region),
            RS_RebuildRegion_CentreZ(region),
            RS_RebuildRegion_InstanceActive(region));
    if( RS_RebuildRegion_InstanceActive(region) )
    {
        int32_t const* grid = RS_RebuildRegion_InstanceGrid(region);

        h = fnv_bytes(h, grid, RS_REBUILD_REGION_ZONES * sizeof(int32_t));
        for( int i = 0; dump && i < RS_REBUILD_REGION_ZONES; i++ )
            if( grid[i] > 0 )
                fprintf(dump, "instance zone %d %d\n", i, grid[i]);
    }
    return h;
}

/* --- the digest ---------------------------------------------------------- */

void
Digest_SetDomain(
    struct Digest* digest,
    enum DigestDomain domain,
    uint64_t value)
{
    assert(digest);
    assert(domain >= 0);
    assert(domain < DIGEST_COUNT);
    digest->v[domain] = value;
    digest->has[domain] = true;
}

char const*
Digest_Name(enum DigestDomain domain)
{
    static char const* const k_names[DIGEST_COUNT] = {
        "varps",  "invs", "stats", "ui",    "cs2",     "players",
        "ptable", "npcs", "zones", "scene", "uiplace", "varserv",
    };

    assert(domain >= 0);
    assert(domain < DIGEST_COUNT);
    return k_names[domain];
}

void
Digest_PrintLine(
    struct Digest const* digest,
    int tick)
{
    char line[512];
    int n;

    assert(digest);
    n = snprintf(line, sizeof(line), "replay: digest tick=%d", tick);
    for( int i = 0; i < DIGEST_COUNT; i++ )
        if( digest->has[i] )
            n += snprintf(
                line + n,
                sizeof(line) - (size_t)n,
                " %s=%016llx",
                Digest_Name((enum DigestDomain)i),
                (unsigned long long)digest->v[i]);
    assert(n < (int)sizeof(line));
    TORIRS_REPORT(
        "%s (clientclock %d, logic cycle %llu)\n", line, digest->client_clock, digest->logic_cycle);
}
