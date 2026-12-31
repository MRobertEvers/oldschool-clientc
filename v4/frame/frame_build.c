#include "frame/frame_build.h"

#include "engine/uitree_builder/uitree_builder.h"
#include "engine/uitree_builder/uitree_builder_bake.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "inv/inv_manager.h"
#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum
{
    OUTER_MOST = 64
};

/* v3's own art, that it has beside the cache, only its bridge to a Scene can show. The letters are
 * the same as the cache's. */
static void
use_cache_art(struct UIBuilderTreeOp* op)
{
    static char const k_own[] = "chrome:";

    if( strncmp(op->font_ref, k_own, sizeof(k_own) - 1) == 0 )
        strcpy(op->font_ref, "b12");
    if( strncmp(op->sprite_ref, k_own, sizeof(k_own) - 1) == 0 )
        op->sprite_ref[0] = '\0';
}

/* These are in every tree of v4 already. */
static bool
is_there(struct UIBuilderTreeOp const* op)
{
    static char const* const k_there[] = {
        "minimenu", "cross", "inkwell", "entity_overlay", "debug_overlay"
    };

    for( size_t i = 0; i < sizeof(k_there) / sizeof(k_there[0]); i++ )
        if( strcmp(op->type, k_there[i]) == 0 )
            return true;
    return false;
}

/* What is to be made. The operations are its own, to be freed; all else is still `says`'. */
static struct UIBuilderManifest
choose(struct UIBuilderManifest const* says)
{
    struct UIBuilderManifest chosen = *says;

    chosen.op_count = 0;
    chosen.ops = ToriMem_Calloc(ToriMem_Ui(), (size_t)says->op_count + 1, sizeof(*chosen.ops));
    assert(chosen.ops);
    for( int i = 0; i < says->op_count; i++ )
    {
        struct UIBuilderTreeOp* const op = &chosen.ops[chosen.op_count];

        if( is_there(&says->ops[i]) )
            continue;
        *op = says->ops[i];
        use_cache_art(op);
        op->kind = UIBUILDER_OP_PUSH_BUILTIN; /* what is in a tab the server says */
        chosen.op_count++;
    }
    return chosen;
}

static void
register_art(
    struct UITreeBuilder* builder,
    struct FrameBuildFrom const* from)
{
    for( int i = 0; i < from->says->sprite_count; i++ )
    {
        struct UIBuilderSpriteReq const* const it = &from->says->sprites[i];

        if( from->pictures[i] > 0 )
            UITreeBuilder_RegisterSprite(
                builder, it->name, from->pictures[i], it->atlas_index, it->atlas_count);
    }
    for( int i = 0; i < from->says->font_count; i++ )
    {
        struct UIBuilderFontReq const* const it = &from->says->fonts[i];

        UITreeBuilder_RegisterFont(builder, it->name, it->archive_id, it->cache_font_id);
    }
}

static bool
is_among(
    int32_t node,
    int32_t const* nodes,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( nodes[i] == node )
            return true;
    return false;
}

/* v3 makes it at the outer edge of the tree. */
static void
bake_under(
    struct UITree* tree,
    int32_t parent,
    struct UITreeBuilder* builder,
    struct UIBuilderManifest const* chosen,
    struct InvManager* invs)
{
    int32_t before[OUTER_MOST];
    int32_t next;
    int count = 0;

    for( int32_t node = tree->root_index; node >= 0; node = UITree_CompNextSibling(tree, node) )
    {
        assert(count < OUTER_MOST);
        before[count++] = node;
    }
    uitree_builder_bake(tree, builder, chosen, invs);
    for( int32_t node = tree->root_index; node >= 0; node = next )
    {
        next = UITree_CompNextSibling(tree, node);
        if( !is_among(node, before, count) )
            (void)UITree_Reparent(tree, node, parent);
    }
}

void
Frame_Build(
    struct UITree* tree,
    int parent,
    struct FrameBuildFrom const* from)
{
    struct UITreeBuilder builder;
    struct InvManager nothing; /* the builder insists on one: the frame itself shows no items */
    struct UIBuilderManifest chosen;
    struct UITreeRoleTable names;

    assert(tree);
    assert(from);
    assert(from->says);
    assert(from->pictures);
    names = *from->names;
    chosen = choose(from->says);
    InvManager_Init(&nothing);
    UITreeBuilder_InitCS1(&builder, from->provider, tree, &nothing, "", "");
    builder.roles = &names;
    register_art(&builder, from);
    bake_under(tree, parent, &builder, &chosen, &nothing);
    UITreeBuilder_Free(&builder);
    InvManager_Free(&nothing);
    ToriMem_Free(ToriMem_Ui(), chosen.ops);
}
