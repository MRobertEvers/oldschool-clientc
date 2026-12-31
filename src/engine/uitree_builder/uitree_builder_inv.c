#include "uitree_builder_inv.h"

#include "uitree_builder.h"
#include "uitree_builder_manifest.h"

#include "inv/inv_manager.h"
#include "ui/uitree.h"

#include <assert.h>
#include <string.h>

void
uitree_builder_inv_seed(
    struct InvManager* invs,
    struct UIBuilderManifest const* manifest)
{
    assert(invs);
    assert(manifest);

    for( int i = 0; i < manifest->inv_count; i++ )
    {
        struct UIBuilderInvSeed const* seed = &manifest->invs[i];
        assert(seed->name[0] != '\0');

        int source_id = InvManager_ResolveSource(invs, seed->name);
        assert(source_id != INV_MANAGER_SOURCE_INVALID);

        int container_id = InvManager_ContainerForSource(invs, source_id);
        assert(container_id >= 0);

        if( seed->item_count <= 0 )
            continue;

        int const* counts = seed->obj_counts;
        int ones_buf[REVCONFIG_INV_MAX_ITEMS];
        if( !counts )
        {
            assert(seed->item_count <= REVCONFIG_INV_MAX_ITEMS);
            for( int s = 0; s < seed->item_count; s++ )
                ones_buf[s] = 1;
            counts = ones_buf;
        }

        int ok = InvManager_ApplyFull(invs, container_id, seed->obj_ids, counts, seed->item_count);
        assert(ok);
        (void)ok; /* assert-only: the OPT=1 lane compiles with -DNDEBUG */
    }
}

void
uitree_builder_inv_bind_tree(
    struct UITree* tree,
    struct UITreeBuilder* builder,
    struct UIBuilderManifest const* manifest,
    struct InvManager* invs)
{
    assert(tree);
    assert(builder);
    assert(manifest);
    assert(invs);

    /* Re-bind any rs_inv / sidebar that still has an inv name on the matching tree op. */
    for( int oi = 0; oi < manifest->op_count; oi++ )
    {
        struct UIBuilderTreeOp const* op = &manifest->ops[oi];
        if( op->inv_name[0] == '\0' )
            continue;

        int source_id = InvManager_ResolveSource(invs, op->inv_name);
        assert(source_id != INV_MANAGER_SOURCE_INVALID);

        UITREE_SCAN_METER(tree);
        for( uint32_t ni = 0; ni < tree->component_count; ni++ )
        {
            if( UITree_CompType(tree, ni) == UIELEM_BUILTIN_SIDEBAR && UITree_CompComponentId(tree, ni) == op->componentno )
            {
                (void)UITree_SetInventorySourceAt(tree, (int32_t)ni, source_id);
            }
            else if( UITree_CompType(tree, ni) == UIELEM_RS_INV && UITree_CompComponentId(tree, ni) == op->componentno )
            {
                (void)UITree_SetInventorySourceAt(tree, (int32_t)ni, source_id);
            }
        }
    }

    (void)builder;
}
