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
    int id = g2(inb);
    if( id == 65535 )
    {
        *layer_inout = g2(inb);
        id = g2(inb);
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
 */

/* Overlayer, comparators and scripts: the same in both variants. */
static void
read_component_scripts(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ConfigComponent* component)
{
    const bool store = component != NULL;

    int overlayer = g1(inb);
    if( overlayer == 0 )
    {
        overlayer = -1;
    }
    else
    {
        overlayer = ((overlayer - 1) << 8) + g1(inb);
    }
    if( store )
        component->overlayer = overlayer;

    int comparatorCount = g1(inb);
    if( comparatorCount > 0 )
    {
        if( store )
        {
            component->comparator_count = comparatorCount;
            component->scriptComparator = RSCACHE_CALLOC(comparatorCount, sizeof(int));
            component->scriptOperand = RSCACHE_CALLOC(comparatorCount, sizeof(int));
        }

        for( int i = 0; i < comparatorCount; i++ )
        {
            int cmp = g1(inb);
            int op = g2(inb);
            if( store )
            {
                component->scriptComparator[i] = cmp;
                component->scriptOperand[i] = op;
            }
        }
    }

    int scriptCount = g1(inb);
    if( scriptCount > 0 )
    {
        if( store )
        {
            component->scripts_count = scriptCount;
            component->scripts = RSCACHE_CALLOC(scriptCount, sizeof(int*));
            component->scripts_lengths = RSCACHE_CALLOC(scriptCount, sizeof(int));
        }

        for( int i = 0; i < scriptCount; i++ )
        {
            int opcodeCount = g2(inb);
            if( store )
            {
                component->scripts_lengths[i] = opcodeCount;
                component->scripts[i] = RSCACHE_CALLOC(opcodeCount, sizeof(int));
            }

            for( int j = 0; j < opcodeCount; j++ )
            {
                int opcode = g2(inb);
                if( store )
                    component->scripts[i][j] = opcode;
            }
        }
    }
}

/* Graphic, model, inventory text, target and option: the same in both
 * variants. */
static void
read_component_tail(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ConfigComponent* component,
    int type,
    int buttonType,
    int width,
    int height)
{
    const bool store = component != NULL;

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_GRAPHIC )
    {
        char* graphic = gstringnewline(inb);
        char* activeGraphic = gstringnewline(inb);
        if( store )
        {
            component->graphic = graphic;
            component->activeGraphic = activeGraphic;
        }
        else
        {
            RSCACHE_FREE(graphic);
            RSCACHE_FREE(activeGraphic);
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_MODEL )
    {
        int model = g1(inb);
        int modelType = 0;
        int modelId = 0;
        if( model != 0 )
        {
            modelType = 1;
            modelId = ((model - 1) << 8) + g1(inb);
        }

        int activeModel = g1(inb);
        int activeModelType = 0;
        int activeModelId = 0;
        if( activeModel != 0 )
        {
            activeModelType = 1;
            activeModelId = ((activeModel - 1) << 8) + g1(inb);
        }

        int anim = g1(inb);
        if( anim == 0 )
        {
            anim = -1;
        }
        else
        {
            anim = ((anim - 1) << 8) + g1(inb);
        }

        int activeAnim = g1(inb);
        if( activeAnim == 0 )
        {
            activeAnim = -1;
        }
        else
        {
            activeAnim = ((activeAnim - 1) << 8) + g1(inb);
        }

        int zoom = g2(inb);
        int xan = g2(inb);
        int yan = g2(inb);

        if( store )
        {
            component->modelType = modelType;
            component->model = modelId;
            component->activeModelType = activeModelType;
            component->activeModel = activeModelId;
            component->anim = anim;
            component->activeAnim = activeAnim;
            component->zoom = zoom;
            component->xan = xan;
            component->yan = yan;
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT )
    {
        if( store )
        {
            component->invSlotObjId = RSCACHE_CALLOC(width * height, sizeof(int));
            component->invSlotObjCount = RSCACHE_CALLOC(width * height, sizeof(int));
        }

        bool center = g1(inb) == 1;
        int font = g1(inb);
        bool shadowed = g1(inb) == 1;
        int colour = g4(inb);
        int marginX = g2b(inb);
        int marginY = g2b(inb);
        bool interactable = g1(inb) == 1;

        if( store )
        {
            component->center = center;
            component->font = font;
            component->shadowed = shadowed;
            component->colour = colour;
            component->marginX = marginX;
            component->marginY = marginY;
            component->interactable = interactable;
            component->iop = RSCACHE_CALLOC(5, sizeof(char*));
        }

        for( int i = 0; i < 5; i++ )
        {
            char* iop = gstringnewline(inb);
            if( store )
            {
                component->iop[i] = iop;
                if( component->iop[i] != NULL && strlen(component->iop[i]) == 0 )
                {
                    RSCACHE_FREE(component->iop[i]);
                    component->iop[i] = NULL;
                }
            }
            else
            {
                RSCACHE_FREE(iop);
            }
        }
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TARGET ||
        type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        char* targetVerb = gstringnewline(inb);
        char* targetText = gstringnewline(inb);
        int targetMask = g2(inb);
        if( store )
        {
            component->targetVerb = targetVerb;
            component->targetText = targetText;
            component->targetMask = targetMask;
        }
        else
        {
            RSCACHE_FREE(targetVerb);
            RSCACHE_FREE(targetText);
        }
    }

    if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TOGGLE ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_SELECT ||
        buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
    {
        char* option = gstringnewline(inb);
        if( store )
        {
            component->option = option;
            if( component->option != NULL && strlen(component->option) == 0 )
            {
                RSCACHE_FREE(component->option);
                if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK )
                    component->option = RSCache_Strdup("Ok");
                else if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TOGGLE )
                    component->option = RSCache_Strdup("Select");
                else if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_SELECT )
                    component->option = RSCache_Strdup("Select");
                else if( buttonType == RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE )
                    component->option = RSCache_Strdup("Continue");
            }
        }
        else
        {
            RSCACHE_FREE(option);
        }
    }
}

/* v2: 245.2, 254, 289. */
static void
read_component_body_v2(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ConfigComponent* component,
    int id,
    int layer)
{
    const bool store = component != NULL;

    if( store )
    {
        component->id = id;
        component->layer = layer;
    }

    int type = g1(inb);
    int buttonType = g1(inb);
    int clientCode = g2(inb);
    int width = g2(inb);
    int height = g2(inb);
    int alpha = g1(inb);

    if( store )
    {
        component->type = type;
        component->buttonType = buttonType;
        component->clientCode = clientCode;
        component->width = width;
        component->height = height;
        component->alpha = alpha;
    }


    read_component_scripts(inb, component);

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        int scroll = g2(inb);
        bool hide = g1(inb) == 1;
        int childCount = g2(inb);

        if( store )
        {
            component->scroll = scroll;
            component->hide = hide;
            component->children_count = childCount;
            component->children = RSCACHE_CALLOC(childCount, sizeof(int));
            component->childX = RSCACHE_CALLOC(childCount, sizeof(int));
            component->childY = RSCACHE_CALLOC(childCount, sizeof(int));
        }

        for( int i = 0; i < childCount; i++ )
        {
            int child = g2(inb);
            int child_x = g2b(inb);
            int child_y = g2b(inb);
            if( store )
            {
                component->children[i] = child;
                component->childX[i] = child_x;
                component->childY[i] = child_y;
            }
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        inb->position += 3;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        if( store )
        {
            component->invSlotObjId = RSCACHE_CALLOC(width * height, sizeof(int));
            component->invSlotObjCount = RSCACHE_CALLOC(width * height, sizeof(int));
        }

        bool draggable = g1(inb) == 1;
        bool interactable = g1(inb) == 1;
        bool usable = g1(inb) == 1;
        bool swappable = g1(inb) == 1;
        int marginX = g1(inb);
        int marginY = g1(inb);

        if( store )
        {
            component->draggable = draggable;
            component->interactable = interactable;
            component->usable = usable;
            component->swappable = swappable;
            component->marginX = marginX;
            component->marginY = marginY;
            component->invSlotOffsetX = RSCACHE_CALLOC(20, sizeof(int));
            component->invSlotOffsetY = RSCACHE_CALLOC(20, sizeof(int));
            component->invSlotGraphic = RSCACHE_CALLOC(20, sizeof(char*));
        }

        for( int i = 0; i < 20; i++ )
        {
            if( g1(inb) == 1 )
            {
                int off_x = g2b(inb);
                int off_y = g2b(inb);
                char* graphic = gstringnewline(inb);
                if( store )
                {
                    component->invSlotOffsetX[i] = off_x;
                    component->invSlotOffsetY[i] = off_y;
                    component->invSlotGraphic[i] = graphic;
                    if( component->invSlotGraphic[i] != NULL &&
                        strlen(component->invSlotGraphic[i]) == 0 )
                    {
                        RSCACHE_FREE(component->invSlotGraphic[i]);
                        component->invSlotGraphic[i] = NULL;
                    }
                }
                else
                {
                    RSCACHE_FREE(graphic);
                }
            }
        }

        if( store )
            component->iop = RSCACHE_CALLOC(5, sizeof(char*));

        for( int i = 0; i < 5; i++ )
        {
            char* iop = gstringnewline(inb);
            if( store )
            {
                component->iop[i] = iop;
                if( component->iop[i] != NULL && strlen(component->iop[i]) == 0 )
                {
                    RSCACHE_FREE(component->iop[i]);
                    component->iop[i] = NULL;
                }
            }
            else
            {
                RSCACHE_FREE(iop);
            }
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_RECT )
    {
        bool fill = g1(inb) == 1;
        if( store )
            component->fill = fill;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT || type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        bool center = g1(inb) == 1;
        int font = g1(inb);
        bool shadowed = g1(inb) == 1;
        if( store )
        {
            component->center = center;
            component->font = font;
            component->shadowed = shadowed;
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        char* text = gstringnewline(inb);
        char* activeText = gstringnewline(inb);
        if( store )
        {
            component->text = text;
            component->activeText = activeText;
        }
        else
        {
            RSCACHE_FREE(text);
            RSCACHE_FREE(activeText);
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED || type == RSCACHE_DAT1_COMPONENT_TYPE_RECT ||
        type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        int colour = g4(inb);
        if( store )
            component->colour = colour;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_RECT || type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        int activeColour = g4(inb);
        int overColour = g4(inb);
        int activeOverColour = g4(inb);
        if( store )
        {
            component->activeColour = activeColour;
            component->overColour = overColour;
            component->activeOverColour = activeOverColour;
        }
    }

    read_component_tail(inb, component, type, buttonType, width, height);
}

/* v1: 225 (Component.unpack, LostCity_JavaClient branch 225). */
static void
read_component_body_v1(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ConfigComponent* component,
    int id,
    int layer)
{
    const bool store = component != NULL;

    if( store )
    {
        component->id = id;
        component->layer = layer;
    }

    int type = g1(inb);
    int buttonType = g1(inb);
    int clientCode = g2(inb);
    int width = g2(inb);
    int height = g2(inb);

    if( store )
    {
        component->type = type;
        component->buttonType = buttonType;
        component->clientCode = clientCode;
        component->width = width;
        component->height = height;
    }


    read_component_scripts(inb, component);

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER )
    {
        int scroll = g2(inb);
        bool hide = g1(inb) == 1;
        int childCount = g1(inb);

        if( store )
        {
            component->scroll = scroll;
            component->hide = hide;
            component->children_count = childCount;
            component->children = RSCACHE_CALLOC(childCount, sizeof(int));
            component->childX = RSCACHE_CALLOC(childCount, sizeof(int));
            component->childY = RSCACHE_CALLOC(childCount, sizeof(int));
        }

        for( int i = 0; i < childCount; i++ )
        {
            int child = g2(inb);
            int child_x = g2b(inb);
            int child_y = g2b(inb);
            if( store )
            {
                component->children[i] = child;
                component->childX[i] = child_x;
                component->childY[i] = child_y;
            }
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        inb->position += 3;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_INV )
    {
        if( store )
        {
            component->invSlotObjId = RSCACHE_CALLOC(width * height, sizeof(int));
            component->invSlotObjCount = RSCACHE_CALLOC(width * height, sizeof(int));
        }

        bool draggable = g1(inb) == 1;
        bool interactable = g1(inb) == 1;
        bool usable = g1(inb) == 1;
        int marginX = g1(inb);
        int marginY = g1(inb);

        if( store )
        {
            component->draggable = draggable;
            component->interactable = interactable;
            component->usable = usable;
            component->marginX = marginX;
            component->marginY = marginY;
            component->invSlotOffsetX = RSCACHE_CALLOC(20, sizeof(int));
            component->invSlotOffsetY = RSCACHE_CALLOC(20, sizeof(int));
            component->invSlotGraphic = RSCACHE_CALLOC(20, sizeof(char*));
        }

        for( int i = 0; i < 20; i++ )
        {
            if( g1(inb) == 1 )
            {
                int off_x = g2b(inb);
                int off_y = g2b(inb);
                char* graphic = gstringnewline(inb);
                if( store )
                {
                    component->invSlotOffsetX[i] = off_x;
                    component->invSlotOffsetY[i] = off_y;
                    component->invSlotGraphic[i] = graphic;
                    if( component->invSlotGraphic[i] != NULL &&
                        strlen(component->invSlotGraphic[i]) == 0 )
                    {
                        RSCACHE_FREE(component->invSlotGraphic[i]);
                        component->invSlotGraphic[i] = NULL;
                    }
                }
                else
                {
                    RSCACHE_FREE(graphic);
                }
            }
        }

        if( store )
            component->iop = RSCACHE_CALLOC(5, sizeof(char*));

        for( int i = 0; i < 5; i++ )
        {
            char* iop = gstringnewline(inb);
            if( store )
            {
                component->iop[i] = iop;
                if( component->iop[i] != NULL && strlen(component->iop[i]) == 0 )
                {
                    RSCACHE_FREE(component->iop[i]);
                    component->iop[i] = NULL;
                }
            }
            else
            {
                RSCACHE_FREE(iop);
            }
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_RECT )
    {
        bool fill = g1(inb) == 1;
        if( store )
            component->fill = fill;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT || type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED )
    {
        bool center = g1(inb) == 1;
        int font = g1(inb);
        bool shadowed = g1(inb) == 1;
        if( store )
        {
            component->center = center;
            component->font = font;
            component->shadowed = shadowed;
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        char* text = gstringnewline(inb);
        char* activeText = gstringnewline(inb);
        if( store )
        {
            component->text = text;
            component->activeText = activeText;
        }
        else
        {
            RSCACHE_FREE(text);
            RSCACHE_FREE(activeText);
        }
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_UNUSED || type == RSCACHE_DAT1_COMPONENT_TYPE_RECT ||
        type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        int colour = g4(inb);
        if( store )
            component->colour = colour;
    }

    if( type == RSCACHE_DAT1_COMPONENT_TYPE_RECT || type == RSCACHE_DAT1_COMPONENT_TYPE_TEXT )
    {
        int activeColour = g4(inb);
        int overColour = g4(inb);
        if( store )
        {
            component->activeColour = activeColour;
            component->overColour = overColour;
        }
    }

    read_component_tail(inb, component, type, buttonType, width, height);
}

typedef void (*read_component_body_fn)(
    struct RSCache_Buffer* inb,
    struct RSCache_Dat1ConfigComponent* component,
    int id,
    int layer);

/* The reader a codec version names. */
static read_component_body_fn
component_reader(int codec_version)
{
    assert(codec_version == 1 || codec_version == 2);
    return codec_version == 1 ? read_component_body_v1 : read_component_body_v2;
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

    if( !src )
        return NULL;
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
    read_component_body_fn const read_component_body = component_reader(codec_version);
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);

    struct RSCache_Dat1ConfigComponentList* component_list =
        RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigComponentList));
    if( !component_list )
        return NULL;
    memset(component_list, 0, sizeof(struct RSCache_Dat1ConfigComponentList));

    int component_count = g2(&buffer);

    component_list->components =
        RSCACHE_CALLOC(component_count, sizeof(struct RSCache_Dat1ConfigComponent*));
    if( !component_list->components )
    {
        RSCACHE_FREE(component_list);
        return NULL;
    }

    component_list->components_count = component_count;

    int layer = -1;
    while( buffer.position < buffer.size )
    {
        int id = read_component_id(&buffer, &layer);
        bool want = !needed;
        if( needed )
            want = id >= 0 && id < needed_count && needed[id];

        struct RSCache_Dat1ConfigComponent* comp = NULL;
        if( want )
        {
            comp = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigComponent));
            if( !comp )
            {
                RSCache_Dat1ConfigComponentListFree(component_list);
                return NULL;
            }
            RSCache_Dat1ConfigComponentInit(comp);
            read_component_body(&buffer, comp, id, layer);
        }
        else
        {
            read_component_body(&buffer, NULL, id, layer);
        }

        if( comp )
        {
            if( needed && comp->type == RSCACHE_DAT1_COMPONENT_TYPE_LAYER && comp->children )
            {
                for( int i = 0; i < comp->children_count; i++ )
                {
                    int child = comp->children[i];
                    if( child >= 0 && child < needed_count )
                        needed[child] = true;
                }
            }

            if( comp->id >= 0 && comp->id < component_count )
                component_list->components[comp->id] = comp;
            else
                RSCache_Dat1ConfigComponentFree(comp);
        }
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
    struct RSCache_Buffer buffer;
    /* Starts at -1 rather than inheriting: a record read on its own has no
     * predecessor to have set it. See the header. */
    int layer = -1;
    int id;

    if( !component || !data || size <= 0 )
        return -1;

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    RSCache_Dat1ConfigComponentInit(component);
    id = read_component_id(&buffer, &layer);
    read_component_body_v2(&buffer, component, id, layer);
    return (int)buffer.position;
}

int
RSCache_Dat1ConfigComponentListPeekCount(
    void* data,
    int size)
{
    if( !data || size < 2 )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    return g2(&buffer);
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
