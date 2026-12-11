#include "dat1_config_component.h"
#include "../rscache_alloc.h"

#include "../rsbuffer.h"
#include "../rscache_profile.h"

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
 * A component record has two wire variants (RSCache_Dat1ConfigComponentCodecVersion):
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
static struct RSCache_Dat1ComponentStr
read_str(struct RSCache_Buffer* inb)
{
    struct RSCache_Dat1ComponentStr s;
    uint32_t const at = inb->position < inb->size ? inb->position : inb->size;
    uint32_t end = at;

    while( end < inb->size && inb->data[end] != '\n' )
        end++;
    s.p = (const char*)(inb->data + at);
    s.len = (int)(end - at);
    inb->position = end < inb->size ? end + 1 : end;
    return s;
}

/* As read_str, with an empty string read as none. */
static struct RSCache_Dat1ComponentStr
read_str_or_none(struct RSCache_Buffer* inb)
{
    struct RSCache_Dat1ComponentStr s = read_str(inb);
    if( s.len == 0 )
        s.p = NULL;
    return s;
}

/* Overlayer, comparators and scripts: the same in both variants. */
static void
read_component_scripts(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    int overlayer = g1(inb);
    if( overlayer == 0 )
        overlayer = -1;
    else
        overlayer = ((overlayer - 1) << 8) + g1(inb);
    v->overlayer = overlayer;

    v->comparator_count = g1(inb);
    v->comparators = inb->data + inb->position;
    inb->position += (uint32_t)v->comparator_count * 3u;

    v->scripts_count = g1(inb);
    v->scripts = inb->data + inb->position;
    for( int i = 0; i < v->scripts_count; i++ )
    {
        int opcodeCount = g2_12(inb);
        inb->position += (uint32_t)opcodeCount * 2u;
    }
}

/* An inventory's 20 slots and its five ops, after its flags: the same in
 * both variants. */
static void
read_component_inv_slots(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    v->has_inv_slots = true;
    for( int i = 0; i < RSCACHE_DAT1_COMPONENT_INV_SLOTS; i++ )
    {
        if( g1(inb) == 1 )
        {
            v->invSlotOffsetX[i] = (int16_t)g2s_12(inb);
            v->invSlotOffsetY[i] = (int16_t)g2s_12(inb);
            v->invSlotGraphic[i] = read_str_or_none(inb);
        }
    }
    v->has_iop = true;
    for( int i = 0; i < RSCACHE_DAT1_COMPONENT_IOPS; i++ )
        v->iop[i] = read_str_or_none(inb);
}

/* Graphic, model, inventory text, target and option: the same in both
 * variants. */
static void
read_component_tail(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    int const type = v->type;
    int const buttonType = v->buttonType;

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_GRAPHIC )
    {
        v->graphic = read_str(inb);
        v->activeGraphic = read_str(inb);
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_MODEL )
    {
        int model = g1(inb);
        if( model != 0 )
        {
            v->modelType = 1;
            v->model = ((model - 1) << 8) + g1(inb);
        }

        int activeModel = g1(inb);
        if( activeModel != 0 )
        {
            v->activeModelType = 1;
            v->activeModel = ((activeModel - 1) << 8) + g1(inb);
        }

        int anim = g1(inb);
        v->anim = anim == 0 ? -1 : ((anim - 1) << 8) + g1(inb);

        int activeAnim = g1(inb);
        v->activeAnim = activeAnim == 0 ? -1 : ((activeAnim - 1) << 8) + g1(inb);

        v->zoom = g2_12(inb);
        v->xan = g2_12(inb);
        v->yan = g2_12(inb);
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT )
    {
        v->center = g1(inb) == 1;
        v->font = g1(inb);
        v->shadowed = g1(inb) == 1;
        v->colour = g4_1234(inb);
        v->marginX = g2s_12(inb);
        v->marginY = g2s_12(inb);
        v->interactable = g1(inb) == 1;
        v->has_iop = true;
        for( int i = 0; i < RSCACHE_DAT1_COMPONENT_IOPS; i++ )
            v->iop[i] = read_str_or_none(inb);
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TARGET ||
        type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        v->targetVerb = read_str(inb);
        v->targetText = read_str(inb);
        v->targetMask = g2_12(inb);
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TOGGLE ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_SELECT ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
    {
        v->option = read_str(inb);
        if( v->option.len == 0 )
        {
            /* The button's own word when the cache leaves it empty. */
            char const* word = "Select";
            if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK )
                word = "Ok";
            else if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
                word = "Continue";
            v->option.p = word;
            v->option.len = (int)strlen(word);
        }
    }
}

/* v2: 245.2, 254, 289. */
static void
read_component_body_v2(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    v->type = g1(inb);
    v->buttonType = g1(inb);
    v->clientCode = g2_12(inb);
    v->width = g2_12(inb);
    v->height = g2_12(inb);
    v->alpha = g1(inb);

    read_component_scripts(inb, v);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        v->scroll = g2_12(inb);
        v->hide = g1(inb) == 1;
        v->children_count = g2_12(inb);
        v->children = inb->data + inb->position;
        inb->position += (uint32_t)v->children_count * 6u;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
        inb->position += 3;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        v->draggable = g1(inb) == 1;
        v->interactable = g1(inb) == 1;
        v->usable = g1(inb) == 1;
        v->swappable = g1(inb) == 1;
        v->marginX = g1(inb);
        v->marginY = g1(inb);
        read_component_inv_slots(inb, v);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT )
        v->fill = g1(inb) == 1;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        v->center = g1(inb) == 1;
        v->font = g1(inb);
        v->shadowed = g1(inb) == 1;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->text = read_str(inb);
        v->activeText = read_str(inb);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED || v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT ||
        v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
        v->colour = g4_1234(inb);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->activeColour = g4_1234(inb);
        v->overColour = g4_1234(inb);
        v->activeOverColour = g4_1234(inb);
    }

    read_component_tail(inb, v);
}

/* v1: 225 (Component.unpack, LostCity_JavaClient branch 225). */
static void
read_component_body_v1(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v)
{
    v->type = g1(inb);
    v->buttonType = g1(inb);
    v->clientCode = g2_12(inb);
    v->width = g2_12(inb);
    v->height = g2_12(inb);

    read_component_scripts(inb, v);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        v->scroll = g2_12(inb);
        v->hide = g1(inb) == 1;
        v->children_count = g1(inb);
        v->children = inb->data + inb->position;
        inb->position += (uint32_t)v->children_count * 6u;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
        inb->position += 3;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        v->draggable = g1(inb) == 1;
        v->interactable = g1(inb) == 1;
        v->usable = g1(inb) == 1;
        v->marginX = g1(inb);
        v->marginY = g1(inb);
        read_component_inv_slots(inb, v);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT )
        v->fill = g1(inb) == 1;

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        v->center = g1(inb) == 1;
        v->font = g1(inb);
        v->shadowed = g1(inb) == 1;
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->text = read_str(inb);
        v->activeText = read_str(inb);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED || v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT ||
        v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
        v->colour = g4_1234(inb);

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_RECT || v->type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        v->activeColour = g4_1234(inb);
        v->overColour = g4_1234(inb);
    }

    read_component_tail(inb, v);
}

typedef void (*read_component_body_fn)(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ComponentView* v);

/* The reader a codec version names. */
static read_component_body_fn
component_reader(int codec_version)
{
    assert(codec_version == 1 || codec_version == 2);
    return codec_version == 1 ? read_component_body_v1 : read_component_body_v2;
}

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
    int codec_version)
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
    component_reader(codec_version)(&buffer, out);
    /* A record runs past the archive only in a damaged one: its counts would
     * have the view's pointers read past the bytes. */
    assert(buffer.position <= buffer.size);
    return (int)buffer.position;
}

bool
RSCache_Dat1ComponentNext(
    const void* data,
    int size,
    int codec_version,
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
    if( *pos_inout >= size )
        return false;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    buffer.position = (uint32_t)*pos_inout;
    id = read_component_id(&buffer, layer_inout);
    *id_out = id;
    *body_out = (int)buffer.position;
    *pos_inout = RSCache_Dat1ComponentViewRead(
        &view, data, size, (int)buffer.position, id, *layer_inout, codec_version);
    return true;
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
            c->scripts[i] = RSCACHE_CALLOC(n, sizeof(int));
            for( int j = 0; j < n; j++ )
                c->scripts[i][j] = (ops[2 * j] << 8) | ops[2 * j + 1];
        }
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        c->scroll = v->scroll;
        c->hide = v->hide;
        c->children_count = v->children_count;
        c->children = RSCACHE_CALLOC(v->children_count, sizeof(int));
        c->childX = RSCACHE_CALLOC(v->children_count, sizeof(int));
        c->childY = RSCACHE_CALLOC(v->children_count, sizeof(int));
        for( int i = 0; i < v->children_count; i++ )
            RSCache_Dat1ComponentViewChild(v, i, &c->children[i], &c->childX[i], &c->childY[i]);
    }

    if( v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV || v->type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT )
    {
        c->invSlotObjId = RSCACHE_CALLOC(v->width * v->height, sizeof(int));
        c->invSlotObjCount = RSCACHE_CALLOC(v->width * v->height, sizeof(int));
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
    int** scripts = pack_bytes(p, c->scripts, (size_t)c->scripts_count * sizeof(int*), sizeof(void*));
    char** slot_graphic = pack_bytes(p, c->invSlotGraphic, 20 * sizeof(char*), sizeof(void*));
    char** iop = pack_bytes(p, c->iop, 5 * sizeof(char*), sizeof(void*));
    struct RSCache_Dat1ConfigComponent tmp;

    tmp.scriptComparator =
        pack_bytes(p, c->scriptComparator, (size_t)c->comparator_count * sizeof(int), sizeof(int));
    tmp.scriptOperand = pack_bytes(p, c->scriptOperand, (size_t)c->comparator_count * sizeof(int), sizeof(int));
    tmp.scripts_lengths = pack_bytes(p, c->scripts_lengths, (size_t)c->scripts_count * sizeof(int), sizeof(int));
    for( int i = 0; c->scripts && i < c->scripts_count; i++ )
    {
        int* script = pack_bytes(p, c->scripts[i], (size_t)c->scripts_lengths[i] * sizeof(int), sizeof(int));
        if( scripts )
            scripts[i] = script;
    }
    tmp.invSlotObjId = pack_bytes(p, c->invSlotObjId, inv * sizeof(int), sizeof(int));
    tmp.invSlotObjCount = pack_bytes(p, c->invSlotObjCount, inv * sizeof(int), sizeof(int));
    tmp.children = pack_bytes(p, c->children, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.childX = pack_bytes(p, c->childX, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.childY = pack_bytes(p, c->childY, (size_t)c->children_count * sizeof(int), sizeof(int));
    tmp.invSlotOffsetX = pack_bytes(p, c->invSlotOffsetX, 20 * sizeof(int), sizeof(int));
    tmp.invSlotOffsetY = pack_bytes(p, c->invSlotOffsetY, 20 * sizeof(int), sizeof(int));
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
    int codec_version)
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

    while( RSCache_Dat1ComponentNext(data, size, codec_version, &pos, &layer, &id, &body) )
    {
        struct RSCache_Dat1ComponentView view;
        struct RSCache_Dat1ConfigComponent* comp;

        if( needed && !(id >= 0 && id < needed_count && needed[id]) )
            continue;
        RSCache_Dat1ComponentViewRead(&view, data, size, body, id, layer, codec_version);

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
        component_list->components[id] = comp;
    }

    config_component_list_pack(component_list);
    return component_list;
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecode(
    void* data,
    int size)
{
    return config_component_list_new_decode_impl(data, size, NULL, 0, 2);
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeCodec(
    void* data,
    int size,
    int codec_version)
{
    return config_component_list_new_decode_impl(data, size, NULL, 0, codec_version);
}

int
RSCache_Dat1ConfigComponentCodecVersion(const struct RSCache* cache)
{
    assert(cache);
    return RSCache_CodecVersionOr(cache, RSCACHE_TYPE_COMPONENT, 2);
}

struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeFiltered(
    void* data,
    int size,
    bool* needed,
    int needed_count)
{
    return config_component_list_new_decode_impl(data, size, needed, needed_count, 2);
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
    end = RSCache_Dat1ComponentViewRead(&view, data, size, (int)buffer.position, id, layer, 2);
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
