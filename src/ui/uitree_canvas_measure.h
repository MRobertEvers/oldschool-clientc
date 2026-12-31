#ifndef UITREE_CANVAS_MEASURE_H
#define UITREE_CANVAS_MEASURE_H
#include "uitree.h"
#include "mem/torirs_mem.h"
#include <assert.h>
#include <stdlib.h>
#include <limits.h>

void UITree_CanvasQuerySetCompact(int enabled);
int UITree_CanvasQueryCompactEnabled(void);

struct UITreeCanvasWidths { int strip, core; };

static inline int
uitree_canvas_hidden(struct UITree const* tree, int32_t idx)
{
    /* The scans' own visibility test, not a copy of it. A copy here left out
     * `mount_hidden`, so once this query became the desktop default the strip
     * read an unmounted panel's right-docked column (264 wide) as chrome: the
     * canvas floor rose from 807 to 1029, every 765x503 window was scaled to
     * 99%, and the soft3d lane paid the scaled-layer composite on every frame.
     * The reference below shares this helper, so parity alone cannot see a
     * test missing from it. */
    return UITree_ComponentHiddenOrOrphaned(tree, idx);
}
static inline int
uitree_canvas_strip(struct UITree const* tree, uint32_t i, int width, int height, int best)
{
    int w=UITree_CompAbsW(tree, i);
    if( w<=0 || UITree_CompAbsX(tree, i)<=0 || UITree_CompWidthMode(tree, i)!=0 ||
        UITree_CompHeightMode(tree, i)!=1 || UITree_CompXMode(tree, i)!=2 ||
        UITree_CompAbsH(tree, i)<height-2 || UITree_CompAbsX(tree, i)+w!=width || w<=best ) return best;
    return uitree_canvas_hidden(tree,(int32_t)i) ? best : w;
}
static inline int
uitree_canvas_core(struct UITree const* tree, uint32_t i, int width, int height, int strip, int best)
{
    if( UITree_CompFreed(tree, i) || UITree_CompWidthMode(tree, i)!=0 || UITree_CompAbsW(tree, i)<=0 ||
        UITree_CompParent(tree, i)<0 || (uint32_t)UITree_CompParent(tree, i)>=tree->component_count ) return best;
    if( UITree_CompAbsW(tree, i)<=UITree_CompAbsW(tree, UITree_CompParent(tree, i)) || UITree_CompWidthMode(tree, UITree_CompParent(tree, i))!=1 ||
        UITree_CompHeightMode(tree, UITree_CompParent(tree, i))!=1 || UITree_CompAbsX(tree, UITree_CompParent(tree, i))!=0 ||
        UITree_CompAbsW(tree, UITree_CompParent(tree, i))!=width-strip || UITree_CompAbsH(tree, UITree_CompParent(tree, i))<height-2 ||
        UITree_CompAbsW(tree, i)<=best ) return best;
    return uitree_canvas_hidden(tree,(int32_t)i) ? best : UITree_CompAbsW(tree, i);
}
static inline struct UITreeCanvasWidths
UITree_CanvasMeasureReference(struct UITree const* tree, int width, int height)
{
    struct UITreeCanvasWidths result={0,0};
    UITREE_SCAN_METER(tree);
    for( uint32_t i=0;i<tree->component_count;i++ ) result.strip=uitree_canvas_strip(tree,i,width,height,result.strip);
    UITREE_SCAN_METER(tree);
    for( uint32_t i=0;i<tree->component_count;i++ ) result.core=uitree_canvas_core(tree,i,width,height,result.strip,result.core);
    return result;
}
static inline void
uitree_canvas_candidate_add(struct UITree* tree,uint32_t id)
{
    if( tree->canvas_candidate_count==tree->canvas_candidate_capacity ) {
        uint32_t cap=tree->canvas_candidate_capacity ? tree->canvas_candidate_capacity*2u : 16u;
        assert(cap>tree->canvas_candidate_capacity);
        assert(cap<=UINT32_MAX/sizeof(uint32_t));
        uint32_t* p=ToriMem_Realloc(ToriMem_Ui(), tree->canvas_candidate_ids,(size_t)cap*sizeof(uint32_t));
        assert(p);
        tree->canvas_candidate_ids=p;tree->canvas_candidate_capacity=cap;
    }
    tree->canvas_candidate_ids[tree->canvas_candidate_count++]=id;
}
static inline struct UITreeCanvasWidths
UITree_CanvasMeasureCompact(struct UITree const* source, int width, int height)
{
    struct UITree* tree=(struct UITree*)source;
    if( !tree->canvas_candidates_valid || tree->canvas_candidate_generation!=tree->generation ||
        tree->canvas_candidate_nodes!=tree->component_count ) {
        tree->canvas_candidates_valid=0;tree->canvas_candidate_count=0;
        /* The top bit tags a strip candidate, so an index must not reach it. */
        assert(tree->component_count<0x80000000u);
        UITREE_SCAN_METER(tree);
        for( uint32_t i=0;i<tree->component_count;i++ ) {
            if( UITree_CompFreed(tree, i) || UITree_CompWidthMode(tree, i)!=0 ) continue;
            if( UITree_CompHeightMode(tree, i)==1 && UITree_CompXMode(tree, i)==2 )
                uitree_canvas_candidate_add(tree,i|0x80000000u);
            if( UITree_CompParent(tree, i)>=0 && (uint32_t)UITree_CompParent(tree, i)<tree->component_count ) {
                if( UITree_CompWidthMode(tree, UITree_CompParent(tree, i))==1 && UITree_CompHeightMode(tree, UITree_CompParent(tree, i))==1 )
                    uitree_canvas_candidate_add(tree,i);
            }
        }
        tree->canvas_candidate_generation=tree->generation;
        tree->canvas_candidate_nodes=tree->component_count;
        tree->canvas_candidates_valid=1;
    }
    struct UITreeCanvasWidths result={0,0};
    for( uint32_t n=0;n<tree->canvas_candidate_count;n++ ) {
        uint32_t id=tree->canvas_candidate_ids[n];
        if( id&0x80000000u ) result.strip=uitree_canvas_strip(tree,id&0x7fffffffu,width,height,result.strip);
    }
    for( uint32_t n=0;n<tree->canvas_candidate_count;n++ ) {
        uint32_t id=tree->canvas_candidate_ids[n];
        if( !(id&0x80000000u) ) result.core=uitree_canvas_core(tree,id,width,height,result.strip,result.core);
    }
    return result;
}
#endif
