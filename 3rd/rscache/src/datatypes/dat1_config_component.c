#include "dat1_config_component.h"
#include "../rscache_alloc.h"

#include "../forms/misc/component_jag_forms.h"
#include "../rsbuffer.h"
#include "../rscache_profile.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
RSCache_Dat1ConfigComponentInit(struct RSCache_Dat1ConfigComponent* component)
{
    memset(component, 0, sizeof(struct RSCache_Dat1ConfigComponent));
    component->id = -1;
    component->layer = -1;
    component->type = -1;
    component->buttonType = -1;
    component->overlayer = -1;
    component->anim = -1;
    component->activeAnim = -1;
    component->targetMask = -1;
}

static int
read_component_id(
    struct RSCache_Buffer* inb,
    int* layer_inout)
{
    int id = g2_12(inb);
    if( id == 65535 )
    {
        *layer_inout = g2_12(inb);
        id = g2_12(inb);
    }
    return id;
}

/*
 * A component record has two wire variants (component_jag_forms.h):
 *
 *   v1  the 225 client's (LostCity_JavaClient branch 225, Component.unpack):
 *       no alpha byte, a one-byte child count, an inventory with no
 *       `swappable` flag, and a rect / text with two colours after its
 *       colour, not three;
 *   v2  the 245.2 / 254 / 289 clients'.
 *
 * One reader per variant (read_component_body_v1 / _v2), each reading the
 * fields that differ inline; the runs the two share are the helpers below.
 * Both read into a RSCache_Dat1ComponentView -- scalars decoded, every
 * variable-length part left where it is in the bytes -- and allocate nothing.
 * The heap record (RSCache_Dat1ConfigComponent) is made from a view by
 * component_from_view.
 */

/* A newline-terminated string, in place: its bytes and length, the
 * terminator consumed. A string the data ends inside runs to the end, as
 * gstrnl reads it. */
void
RSCache_Dat1ComponentViewInit(struct RSCache_Dat1ComponentView* v)
{
    assert(v);
    memset(v, 0, sizeof(*v));
    v->id = -1;
    v->layer = -1;
    v->type = -1;
    v->buttonType = -1;
    v->overlayer = -1;
    v->anim = -1;
    v->activeAnim = -1;
    v->targetMask = -1;
}

int
RSCache_Dat1ComponentViewRead(
    struct RSCache_Dat1ComponentView* out,
    const void* data,
    int size,
    int body,
    int id,
    int layer,
    const struct RSCache_Dat1ComponentForm* form)
{
    struct RSCache_Buffer buffer;

    assert(out);
    assert(data);
    assert(size > 0);
    assert(body >= 0);
    assert(body <= size);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    buffer.position = (uint32_t)body;
    RSCache_Dat1ComponentViewInit(out);
    out->id = id;
    out->layer = layer;
    assert(form);
    form->read(&buffer, out);
    /* A record runs past the archive only in a damaged one: its counts would
     * have the view's pointers read past the bytes. That is data, so a decode
     * failure (-1), not the assert it used to be. */
    if( RSCache_BufferShortRead(&buffer) || buffer.position > buffer.size )
        return -1;
    /* An inventory's slots are width x height, allocated on decode and stored
     * nowhere in the record: a size past any real grid (two u16s reach 4G
     * slots) is damage, not an allocation to attempt (as C1 for IF1 grids). */
    if( (out->type == RSCACHE_DAT1_COMPONENT_TYPE_INV ||
         out->type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT) &&
        (out->width < 0 || out->height < 0 ||
         (int64_t)out->width * (int64_t)out->height > RSCACHE_DAT1_COMPONENT_INV_MAX_CELLS) )
        return -1;
    return (int)buffer.position;
}

bool
RSCache_Dat1ComponentNext(
    const void* data,
    int size,
    const struct RSCache_Dat1ComponentForm* form,
    int* pos_inout,
    int* layer_inout,
    int* id_out,
    int* body_out)
{
    struct RSCache_Buffer buffer;
    struct RSCache_Dat1ComponentView view;
    int id;

    assert(data);
    assert(pos_inout);
    assert(layer_inout);
    assert(id_out);
    assert(body_out);
    if( *pos_inout < 0 || *pos_inout >= size )
        return false;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    buffer.position = (uint32_t)*pos_inout;
    id = read_component_id(&buffer, layer_inout);
    if( RSCache_BufferShortRead(&buffer) )
    {
        *pos_inout = -1;
        return false;
    }
    *id_out = id;
    *body_out = (int)buffer.position;
    *pos_inout = RSCache_Dat1ComponentViewRead(
        &view, data, size, (int)buffer.position, id, *layer_inout, form);
    return *pos_inout >= 0;
}

const uint8_t*
RSCache_Dat1ComponentViewScript(
    const struct RSCache_Dat1ComponentView* v,
    int index,
    int* length_out)
{
    const uint8_t* at;

    assert(v);
    assert(length_out);
    assert(index >= 0);
    assert(index < v->scripts_count);
    at = v->scripts;
    for( int i = 0;; i++ )
    {
        int const n = (at[0] << 8) | at[1];
        if( i == index )
        {
            *length_out = n;
            return at + 2;
        }
        at += 2 + 2 * n;
    }
}

/* ---- the heap record, made from a view ------------------------------------ */

static char*
str_dup(struct RSCache_Dat1ComponentStr s)
{
    char* out;

    if( !s.p )
        return NULL;
    out = RSCACHE_MALLOC((size_t)s.len + 1);
    assert(out);
    memcpy(out, s.p, (size_t)s.len);
    out[s.len] = '\0';
    return out;
}

/* `c` (initialised) takes `v`'s fields, every array and string copied into
 * its own block, as the decode has always made them. */
static void
component_from_view(
    struct RSCache_Dat1ConfigComponent* c,
    const struct RSCache_Dat1ComponentView* v)
{
    c->id = v->id;
    c->layer = v->layer;
    c->type = v->type;
    c->buttonType = v->buttonType;
    c->clientCode = v->clientCode;
    c->width = v->width;
    c->height = v->height;
    c->alpha = v->alpha;
    c->overlayer = v->overlayer;

    if( v->comparator_count > 0 )
    {
        c->comparator_count = v->comparator_count;
        c->scriptComparator = RSCACHE_CALLOC(v->comparator_count, sizeof(int));
        c->scriptOperand = RSCACHE_CALLOC(v->comparator_count, sizeof(int));
        assert(c->scriptComparator);
        assert(c->scriptOperand);
        for( int i = 0; i < v->comparator_count; i++ )
            RSCache_Dat1ComponentViewComparator(v, i, &c->scriptComparator[i], &c->scriptOperand[i]);
    }
    if( v->scripts_count > 0 )
    {
        c->scripts_count = v->scripts_count;
        c->scripts = RSCACHE_CALLOC(v->scripts_count, sizeof(int*));
        c->scripts_lengths = RSCACHE_CALLOC(v->scripts_count, sizeof(int));
        assert(c->scripts);
        assert(c->scripts_lengths);
        for( int i = 0; i < v->scripts_count; i++ )
        {
            int n;
            const uint8_t* ops = RSCache_Dat1ComponentViewScript(v, i, &n);
            c->scripts_lengths[i] = n;
            if( n <= 0 )
                continue;
            c->scripts[i] = RSCACHE_CALLOC(n, sizeof(int));
            assert(c->scripts[i]);
            for( int j = 0; j < n; j++ )
                c->scripts[i][j] = (ops[2 * j] << 8) | ops[2 * j + 1];
        }
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        c->scroll = v->scroll;
        c->hide = v->hide;
        c->children_count = v->children_count;
        if( v->children_count > 0 )
        {
            c->children = RSCACHE_CALLOC(v->children_count, sizeof(int));
            c->childX = RSCACHE_CALLOC(v->children_count, sizeof(int));
            c->childY = RSCACHE_CALLOC(v->children_count, sizeof(int));
            assert(c->children);
            assert(c->childX);
            assert(c->childY);
        }
        for( int i = 0; i < v->children_count; i++ )
            RSCache_Dat1ComponentViewChild(v, i, &c->children[i], &c->childX[i], &c->childY[i]);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV || v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT )
    {
        /* Bounded by RSCache_Dat1ComponentViewRead. */
        int cells = v->width * v->height;
        if( cells > 0 )
        {
            c->invSlotObjId = RSCACHE_CALLOC(cells, sizeof(int));
            c->invSlotObjCount = RSCACHE_CALLOC(cells, sizeof(int));
            assert(c->invSlotObjId);
            assert(c->invSlotObjCount);
        }
    }
    c->draggable = v->draggable;
    c->interactable = v->interactable;
    c->usable = v->usable;
    c->swappable = v->swappable;
    c->marginX = v->marginX;
    c->marginY = v->marginY;
    if( v->has_inv_slots )
    {
        c->invSlotOffsetX = RSCACHE_CALLOC(RSCACHE_DAT1_COMPONENT_INV_SLOTS, sizeof(int));
        c->invSlotOffsetY = RSCACHE_CALLOC(RSCACHE_DAT1_COMPONENT_INV_SLOTS, sizeof(int));
        c->invSlotGraphic = RSCACHE_CALLOC(RSCACHE_DAT1_COMPONENT_INV_SLOTS, sizeof(char*));
        assert(c->invSlotOffsetX);
        assert(c->invSlotOffsetY);
        assert(c->invSlotGraphic);
        for( int i = 0; i < RSCACHE_DAT1_COMPONENT_INV_SLOTS; i++ )
        {
            c->invSlotOffsetX[i] = v->invSlotOffsetX[i];
            c->invSlotOffsetY[i] = v->invSlotOffsetY[i];
            c->invSlotGraphic[i] = str_dup(v->invSlotGraphic[i]);
        }
    }
    if( v->has_iop )
    {
        c->iop = RSCACHE_CALLOC(RSCACHE_DAT1_COMPONENT_IOPS, sizeof(char*));
        assert(c->iop);
        for( int i = 0; i < RSCACHE_DAT1_COMPONENT_IOPS; i++ )
            c->iop[i] = str_dup(v->iop[i]);
    }

    c->fill = v->fill;
    c->center = v->center;
    c->font = v->font;
    c->shadowed = v->shadowed;
    c->colour = v->colour;
    c->activeColour = v->activeColour;
    c->overColour = v->overColour;
    c->activeOverColour = v->activeOverColour;
    c->text = str_dup(v->text);
    c->activeText = str_dup(v->activeText);
    c->graphic = str_dup(v->graphic);
    c->activeGraphic = str_dup(v->activeGraphic);

    c->modelType = v->modelType;
    c->model = v->model;
    c->activeModelType = v->activeModelType;
    c->activeModel = v->activeModel;
    c->anim = v->anim;
    c->activeAnim = v->activeAnim;
    c->zoom = v->zoom;
    c->xan = v->xan;
    c->yan = v->yan;

    c->targetVerb = str_dup(v->targetVerb);
    c->targetText = str_dup(v->targetText);
    c->targetMask = v->targetMask;
    c->option = str_dup(v->option);
}

/* ---- packing a decoded list ---------------------------------------------- */

/* Where the next array goes in a pack: `at` bytes into the block, aligned for
 * its element. With `block` NULL it only measures. */
struct ComponentPack
{
    unsigned char* block;
    size_t at;
};

static void*
pack_bytes(
    struct ComponentPack* p,
    const void* src,
    size_t bytes,
    size_t align)
{
    void* dst;

    assert(src);
    p->at = (p->at + align - 1) & ~(align - 1);
    dst = p->block ? p->block + p->at : NULL;
    if( dst && bytes > 0 )
        memcpy(dst, src, bytes);
    p->at += bytes;
    return dst;
}

/*
 * An array the component may not have (scripts, comparators, an inventory
 * grid, slot offsets: each NULL when its type or its stream leaves it out),
 * packed only when it is there. Absent stays absent (NULL) in the pack; the
 * old code handed NULL to pack_bytes and asserted on cache254.lostcity's real
 * interfaces (C2).
 */
static void*
pack_optional(
    struct ComponentPack* p,
    const void* src,
    size_t bytes,
    size_t align)
{
    return src ? pack_bytes(p, src, bytes, align) : NULL;
}

static char*
pack_string(
    struct ComponentPack* p,
    const char* str)
{
    return str ? pack_bytes(p, str, strlen(str) + 1, 1) : NULL;
}

/* Every array and string `c` owns, into the pack; `out` (when the pack has a
 * block) takes the copies. The sizes are the decode's own: each array is
 * paired with the count it was allocated by. */
static void
pack_component(
    struct ComponentPack* p,
    const struct RSCache_Dat1ConfigComponent* c,
    struct RSCache_Dat1ConfigComponent* out)
{
    size_t const inv = (size_t)(c->width > 0 ? c->width : 0) * (size_t)(c->height > 0 ? c->height : 0);
    int** scripts = pack_optional(p, c->scripts, (size_t)c->scripts_count * sizeof(int*), sizeof(void*));
    char** slot_graphic = pack_optional(p, c->invSlotGraphic, 20 * sizeof(char*), sizeof(void*));
    char** iop = pack_optional(p, c->iop, 5 * sizeof(char*), sizeof(void*));
    struct RSCache_Dat1ConfigComponent tmp;

    tmp.scriptComparator =
        pack_optional(p, c->scriptComparator, (size_t)c->comparator_count * sizeof(int), sizeof(int));
    tmp.scriptOperand = pack_optional(p, c->scriptOperand, (size_t)c->comparator_count * sizeof(int), sizeof(int));
    tmp.scripts_lengths = pack_optional(p, c->scripts_lengths, (size_t)c->scripts_count * sizeof(int), sizeof(int));
    for( int i = 0; c->scripts && i < c->scripts_count; i++ )
    {
        int* script = pack_optional(p, c->scripts[i], (size_t)c->scripts_lengths[i] * sizeof(int), sizeof(int));
        if( scripts )
            scripts[i] = script;
    }
    tmp.invSlotObjId = pack_optional(p, c->invSlotObjId, inv * sizeof(int), sizeof(int));
    tmp.invSlotObjCount = pack_optional(p, c->invSlotObjCount, inv * sizeof(int), sizeof(int));
    tmp.children = pack_optional(p, c->children, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.childX = pack_optional(p, c->childX, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.childY = pack_optional(p, c->childY, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.invSlotOffsetX = pack_optional(p, c->invSlotOffsetX, 20 * sizeof(int), sizeof(int));
    tmp.invSlotOffsetY = pack_optional(p, c->invSlotOffsetY, 20 * sizeof(int), sizeof(int));
    for( int i = 0; c->invSlotGraphic && i < 20; i++ )
    {
        char* str = pack_string(p, c->invSlotGraphic[i]);
        if( slot_graphic )
            slot_graphic[i] = str;
    }
    for( int i = 0; c->iop && i < 5; i++ )
    {
        char* str = pack_string(p, c->iop[i]);
        if( iop )
            iop[i] = str;
    }
    tmp.targetVerb = pack_string(p, c->targetVerb);
    tmp.targetText = pack_string(p, c->targetText);
    tmp.option = pack_string(p, c->option);
    tmp.text = pack_string(p, c->text);
    tmp.activeText = pack_string(p, c->activeText);
    tmp.graphic = pack_string(p, c->graphic);
    tmp.activeGraphic = pack_string(p, c->activeGraphic);
    /* null-sentinel: NULL out: pack the strings and keep no copy */
    if( !out )
        return;
    *out = *c;
    out->scripts = scripts;
    out->invSlotGraphic = slot_graphic;
    out->iop = iop;
    out->scriptComparator = tmp.scriptComparator;
    out->scriptOperand = tmp.scriptOperand;
    out->scripts_lengths = tmp.scripts_lengths;
    out->invSlotObjId = tmp.invSlotObjId;
    out->invSlotObjCount = tmp.invSlotObjCount;
    out->children = tmp.children;
    out->childX = tmp.childX;
    out->childY = tmp.childY;
    out->invSlotOffsetX = tmp.invSlotOffsetX;
    out->invSlotOffsetY = tmp.invSlotOffsetY;
    out->targetVerb = tmp.targetVerb;
    out->targetText = tmp.targetText;
    out->option = tmp.option;
    out->text = tmp.text;
    out->activeText = tmp.activeText;
    out->graphic = tmp.graphic;
    out->activeGraphic = tmp.activeGraphic;
}

/* The whole list into one component array and one block (see
 * RSCache_Dat1ConfigComponentList::packed): measure, carve, then free what the
 * decode allocated. */
static void
config_component_list_pack(struct RSCache_Dat1ConfigComponentList* list)
{
    struct ComponentPack p = { NULL, 0 };
    int n = 0;
    int k = 0;

    assert(list);
    assert(!list->packed);
    for( int i = 0; i < list->components_count; i++ )
        if( list->components[i] )
        {
            pack_component(&p, list->components[i], NULL);
            n++;
        }
    if( n == 0 )
        return;

    list->packed = RSCACHE_MALLOC((size_t)n * sizeof(*list->packed));
    assert(list->packed);
    list->packed_block = RSCACHE_MALLOC(p.at > 0 ? p.at : 8u);
    assert(list->packed_block);
    {
        size_t const measured = p.at;

        p.block = list->packed_block;
        p.at = 0;
        for( int i = 0; i < list->components_count; i++ )
        {
            struct RSCache_Dat1ConfigComponent* c = list->components[i];
            if( !c )
                continue;
            pack_component(&p, c, &list->packed[k]);
            RSCache_Dat1ConfigComponentFree(c);
            list->components[i] = &list->packed[k];
            k++;
        }
        assert(p.at == measured);
    }
}

static struct RSCache_Dat1ConfigComponentList*
config_component_list_new_decode_impl(
    void* data,
    int size,
    bool* needed,
    int needed_count,
    const struct RSCache_Dat1ComponentForm* form)
{
    struct RSCache_Dat1ConfigComponentList* component_list;
    int component_count;
    int pos = RSCACHE_DAT1_COMPONENT_FIRST_RECORD;
    int layer = -1;
    int id;
    int body;

    component_list = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigComponentList));
    assert(component_list);
    memset(component_list, 0, sizeof(struct RSCache_Dat1ConfigComponentList));

    component_count = RSCache_Dat1ConfigComponentListPeekCount(data, size);
    component_list->components =
        RSCACHE_CALLOC(component_count, sizeof(struct RSCache_Dat1ConfigComponent*));
    assert(component_list->components || component_count == 0);
    component_list->components_count = component_count;

    while( RSCache_Dat1ComponentNext(data, size, form, &pos, &layer, &id, &body) )
    {
        struct RSCache_Dat1ComponentView view;
        struct RSCache_Dat1ConfigComponent* comp;

        if( needed && !(id >= 0 && id < needed_count && needed[id]) )
            continue;
        RSCache_Dat1ComponentViewRead(&view, data, size, body, id, layer, form);

        if( needed && view.type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
        {
            for( int i = 0; i < view.children_count; i++ )
            {
                int child;
                int child_x;
                int child_y;
                RSCache_Dat1ComponentViewChild(&view, i, &child, &child_x, &child_y);
                if( child >= 0 && child < needed_count )
                    needed[child] = true;
            }
        }

        if( id < 0 || id >= component_count )
            continue;
        comp = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigComponent));
        assert(comp);
        RSCache_Dat1ConfigComponentInit(comp);
        component_from_view(comp, &view);
        /* A later record of the same id replaces the earlier. */
        if( component_list->components[id] )
        {
            RSCache_Dat1ConfigComponentFreeInplace(component_list->components[id]);
            RSCACHE_FREE(component_list->components[id]);
        }
        component_list->components[id] = comp;
    }

    /* A record that runs past the archive: the archive is damaged. */
    if( pos < 0 )
    {
        for( int i = 0; i < component_count; i++ )
        {
            if( component_list->components[i] )
            {
                RSCache_Dat1ConfigComponentFreeInplace(component_list->components[i]);
                RSCACHE_FREE(component_list->components[i]);
            }
        }
        RSCACHE_FREE(component_list->components);
        RSCACHE_FREE(component_list);
        return NULL;
    }

    config_component_list_pack(component_list);
    return component_list;
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecode(
    void* data,
    int size)
{
    return config_component_list_new_decode_impl(data, size, NULL, 0, &component_jag_v2);
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeForm(
    void* data,
    int size,
    const struct RSCache_Dat1ComponentForm* form)
{
    assert(form);
    return config_component_list_new_decode_impl(data, size, NULL, 0, form);
}

const struct RSCache_Dat1ComponentForm*
RSCache_Dat1ConfigComponentForm(const struct RSCache* cache)
{
    const struct RSCache_Dat1ComponentForm* form = RSCache_ProfileRev(cache)->misc.component_jag;
    assert(form);
    return form;
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeFiltered(
    void* data,
    int size,
    bool* needed,
    int needed_count)
{
    return config_component_list_new_decode_impl(data, size, needed, needed_count, &component_jag_v2);
}

int
RSCache_Dat1ConfigComponentDecodeInplace(
    struct RSCache_Dat1ConfigComponent* component,
    const void* data,
    int size)
{
    struct RSCache_Dat1ComponentView view;
    struct RSCache_Buffer buffer;
    /* Starts at -1 rather than inheriting: a record read on its own has no
     * predecessor to have set it. See the header. */
    int layer = -1;
    int id;
    int end;

    if( size <= 0 )
        return -1;
    assert(component);
    assert(data);

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    RSCache_Dat1ConfigComponentInit(component);
    id = read_component_id(&buffer, &layer);
    end = RSCache_Dat1ComponentViewRead(&view, data, size, (int)buffer.position, id, layer, &component_jag_v2);
    if( end < 0 || RSCache_BufferShortRead(&buffer) )
        return -1;
    component_from_view(component, &view);
    return end;
}

int
RSCache_Dat1ConfigComponentListPeekCount(
    void* data,
    int size)
{
    if( size < 2 )
        return 0;
    assert(data);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    return g2_12(&buffer);
}

void
RSCache_Dat1ConfigComponentFreeInplace(struct RSCache_Dat1ConfigComponent* c)
{
    if( !c )
        return;

    RSCACHE_FREE(c->scriptComparator);
    RSCACHE_FREE(c->scriptOperand);

    if( c->scripts )
    {
        for( int i = 0; i < c->scripts_count; i++ )
            RSCACHE_FREE(c->scripts[i]);
        RSCACHE_FREE(c->scripts);
    }
    RSCACHE_FREE(c->scripts_lengths);

    RSCACHE_FREE(c->invSlotObjId);
    RSCACHE_FREE(c->invSlotObjCount);

    RSCACHE_FREE(c->children);
    RSCACHE_FREE(c->childX);
    RSCACHE_FREE(c->childY);

    RSCACHE_FREE(c->invSlotOffsetX);
    RSCACHE_FREE(c->invSlotOffsetY);

    if( c->invSlotGraphic )
    {
        for( int i = 0; i < 20; i++ )
            RSCACHE_FREE(c->invSlotGraphic[i]);
        RSCACHE_FREE(c->invSlotGraphic);
    }

    if( c->iop )
    {
        for( int i = 0; i < 5; i++ )
            RSCACHE_FREE(c->iop[i]);
        RSCACHE_FREE(c->iop);
    }

    RSCACHE_FREE(c->targetVerb);
    RSCACHE_FREE(c->targetText);
    RSCACHE_FREE(c->option);
    RSCACHE_FREE(c->text);
    RSCACHE_FREE(c->activeText);
    RSCACHE_FREE(c->graphic);
    RSCACHE_FREE(c->activeGraphic);

    /*
     * Re-initialised rather than merely null-cleared, and that is deliberate:
     * every owned pointer here is paired with a count or a fixed width the
     * frees above read (`scripts_count`, the 20 inv slots, the 5 iops), so
     * zeroing the pointers while leaving the counts would leave a struct whose
     * two halves disagree. A full re-init also restores the -1 defaults, which
     * is the state a fresh record is in.
     */
    RSCache_Dat1ConfigComponentInit(c);
}

void
RSCache_Dat1ConfigComponentFree(struct RSCache_Dat1ConfigComponent* c)
{
    if( !c )
        return;
    RSCache_Dat1ConfigComponentFreeInplace(c);
    RSCACHE_FREE(c);
}

void
RSCache_Dat1ConfigComponentListFree(struct RSCache_Dat1ConfigComponentList* list)
{
    if( !list )
        return;
    if( list->packed )
    {
        /* Every component and every array is in the two packed blocks. */
        RSCACHE_FREE(list->packed_block);
        RSCACHE_FREE(list->packed);
    }
    else
        for( int i = 0; i < list->components_count; i++ )
            RSCache_Dat1ConfigComponentFree(list->components[i]);
    RSCACHE_FREE(list->components);
    RSCACHE_FREE(list);
}
