/*
 * Interface components (`struct RSCache_Dat2Component`): the decode and encode
 * bodies the component forms share (component_forms.h). Moved verbatim from
 * src/datatypes/dat2_component.c, with the layout tests replaced by what the
 * form passes in: type 6's model-id reader/writer, and which IF3 body runs.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_forms.h"

#include "../../datatypes/dat2_component.h"
#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

/* Localised defaults (LocalisedText in Java) */
static const char k_component_option_ok[] = "Ok";
static const char k_component_option_select[] = "Select";
static const char k_component_option_continue[] = "Continue";

/* Type 6's model ids, the one width the OldSchool forms differ in. */
static int32_t
component_model_u16_get(struct RSCache_Buffer* buf)
{
    int32_t id = g2_12(buf);
    return id == 65535 ? -1 : id;
}

static void
component_model_u16_put(
    struct RSCache_Buffer* buf,
    int32_t id)
{
    p2_12(buf, id == -1 ? 65535 : id);
}

static int32_t
component_model_i32_get(struct RSCache_Buffer* buf)
{
    return (int32_t)g4_1234(buf);
}

static void
component_model_i32_put(
    struct RSCache_Buffer* buf,
    int32_t id)
{
    p4_1234(buf, id);
}

static char*
component_read_jstring(struct RSCache_Buffer* buf)
{
    char* s = gjstr(buf);
    return s ? s : RSCache_Strdup("");
}

static void
component_free_script_vars(
    struct RSCache_Dat2ComponentScriptVar* v,
    int32_t n)
{
    if( !v )
        return;
    for( int32_t i = 0; i < n; i++ )
    {
        if( v[i].type == RSCACHE_DAT2_COMPONENT_SCRIPT_VAR_STRING && v[i].value.s )
            RSCACHE_FREE(v[i].value.s);
    }
    RSCACHE_FREE(v);
}

static struct RSCache_Dat2ComponentScriptVar*
component_read_arguments(
    struct RSCache_Buffer* buf,
    int32_t* outLen,
    bool* hasHook)
{
    int32_t len = g1(buf);
    if( len == 0 )
    {
        *outLen = 0;
        return NULL;
    }
    struct RSCache_Dat2ComponentScriptVar* args =
        RSCACHE_CALLOC((size_t)len, sizeof(struct RSCache_Dat2ComponentScriptVar));
    assert(args);
    for( int32_t i = 0; i < len; i++ )
    {
        int t = g1(buf);
        if( t == 0 )
        {
            args[i].type = RSCACHE_DAT2_COMPONENT_SCRIPT_VAR_INT;
            args[i].value.i = (int32_t)g4_1234(buf);
        }
        else
        {
            args[i].type = RSCACHE_DAT2_COMPONENT_SCRIPT_VAR_STRING;
            args[i].value.s = component_read_jstring(buf);
        }
    }
    *outLen = len;
    if( hasHook )
        *hasHook = true;
    return args;
}

static int32_t*
component_read_triggers(
    struct RSCache_Buffer* buf,
    int32_t* outLen)
{
    int32_t len = g1(buf);
    if( len == 0 )
    {
        *outLen = 0;
        return NULL;
    }
    int32_t* t = RSCACHE_MALLOC(sizeof(int32_t) * (size_t)len);
    assert(t);
    for( int32_t i = 0; i < len; i++ )
        t[i] = (int32_t)g4_1234(buf);
    *outLen = len;
    return t;
}


/*
 * C1: the inventory grid of an IF1 type 2 / 7 component, baseWidth x
 * baseHeight cells of object state. Both are u16s from the file, so the
 * product can pass INT_MAX (undefined in the old int multiply) and ask for
 * gigabytes. The cells are not in the file -- a real 9x24 grid is described
 * by 54 bytes -- so the remaining input cannot bound them; the slot ids that
 * address an inventory can: a grid past 65536 cells is not an inventory and
 * the component is rejected (the read latched, so the decode fails). Real
 * OldSchool grids are at most 216 cells.
 */
#define COMPONENT_IF1_GRID_MAX_CELLS 65536

static bool
component_if1_grid_alloc(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    int64_t cells = (int64_t)self->baseWidth * (int64_t)self->baseHeight;
    if( cells < 0 || cells > COMPONENT_IF1_GRID_MAX_CELLS )
    {
        buf->short_read = true;
        return false;
    }
    if( cells == 0 )
        return true;
    self->objCounts = RSCACHE_CALLOC((size_t)cells, sizeof(int32_t));
    self->objTypes = RSCACHE_CALLOC((size_t)cells, sizeof(int32_t));
    assert(self->objCounts);
    assert(self->objTypes);
    return true;
}

/* IF1: `model_get` reads type 6's two model ids (the one width the forms
 * differ in). */
static void
component_if1_get(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf,
    int32_t (*model_get)(struct RSCache_Buffer*))
{
    self->if3 = false;
    self->clickMask = 0;
    self->type = g1(buf);
    self->buttonType = g1(buf);
    self->clientCode = g2_12(buf);
    self->baseX = g2s_12(buf);
    self->baseY = g2s_12(buf);
    self->baseWidth = g2_12(buf);
    self->baseHeight = g2_12(buf);

    self->heightMode = 0;
    self->xMode = 0;
    self->yMode = 0;
    self->widthMode = 0;

    self->transparency = g1(buf);
    self->layer = g2_12(buf);
    if( self->layer == 65535 )
        self->layer = -1;
    else
        self->layer += self->id & (int32_t)0xFFFF0000u;

    self->linkedComponentId = g2_12(buf);
    if( self->linkedComponentId == 65535 )
        self->linkedComponentId = -1;

    int32_t condCount = g1(buf);
    if( condCount > 0 )
    {
        self->cs1ComparisonLen = condCount;
        self->cs1ComparisonOpcodes = RSCACHE_MALLOC(sizeof(int32_t) * (size_t)condCount);
        assert(self->cs1ComparisonOpcodes);
        self->cs1ComparisonOperands = RSCACHE_MALLOC(sizeof(int32_t) * (size_t)condCount);
        assert(self->cs1ComparisonOperands);
        for( int32_t i = 0; i < condCount; i++ )
        {
            self->cs1ComparisonOpcodes[i] = g1(buf);
            self->cs1ComparisonOperands[i] = g2_12(buf);
        }
    }

    int32_t scriptCount = g1(buf);
    if( scriptCount > 0 )
    {
        self->cs1ScriptsLen = scriptCount;
        self->cs1Scripts = RSCACHE_CALLOC((size_t)scriptCount, sizeof(int32_t*));
        assert(self->cs1Scripts);
        self->cs1ScriptsLengths = RSCACHE_CALLOC((size_t)scriptCount, sizeof(int32_t));
        assert(self->cs1ScriptsLengths);
        for( int32_t i = 0; i < scriptCount; i++ )
        {
            int32_t opCount = g2_12(buf);
            /* Each op is two bytes: a count past what is left is a truncated
             * record, and must not size an allocation. */
            if( (uint32_t)opCount > RSCache_BufferRemaining(buf) / 2u )
            {
                buf->short_read = true;
                return;
            }
            self->cs1ScriptsLengths[i] = opCount;
            if( opCount == 0 )
                continue;
            self->cs1Scripts[i] = RSCACHE_MALLOC(sizeof(int32_t) * (size_t)opCount);
            assert(self->cs1Scripts[i]);
            for( int32_t j = 0; j < opCount; j++ )
            {
                int32_t v = g2_12(buf);
                self->cs1Scripts[i][j] = (v == 65535) ? -1 : v;
            }
        }
    }

    if( self->type == 0 )
    {
        self->scrollHeight = g2_12(buf);
        self->hidden = (g1(buf) == 1);
    }
    if( self->type == 1 )
    {
        g2_12(buf);
        g1(buf);
    }
    if( self->type == 2 )
    {
        self->widthMode = 3;
        self->heightMode = 3;
        if( !component_if1_grid_alloc(self, buf) )
            return;

        int32_t local282 = g1(buf);
        int32_t local286 = g1(buf);
        if( local282 == 1 )
            self->clickMask |= 0x10000000;
        int32_t local297 = g1(buf);
        if( local286 == 1 )
            self->clickMask |= 0x40000000;
        int32_t local309 = g1(buf);
        if( local297 == 1 )
            self->clickMask |= INT32_MIN;
        if( local309 == 1 )
            self->clickMask |= 0x20000000;

        self->marginX = g1(buf);
        self->marginY = g1(buf);

        self->invSlotOffsetX = RSCACHE_CALLOC(20, sizeof(int32_t));
        assert(self->invSlotOffsetX);
        self->invSlotOffsetY = RSCACHE_CALLOC(20, sizeof(int32_t));
        assert(self->invSlotOffsetY);
        self->invSlotGraphicId = RSCACHE_CALLOC(20, sizeof(int32_t));
        assert(self->invSlotGraphicId);
        for( int i = 0; i < 20; i++ )
        {
            int32_t flag = g1(buf);
            self->invSlotPresent[i] = (uint8_t)(flag == 1);
            if( flag == 1 )
            {
                self->invSlotOffsetX[i] = g2s_12(buf);
                self->invSlotOffsetY[i] = g2s_12(buf);
                self->invSlotGraphicId[i] = (int32_t)g4_1234(buf);
            }
            else
                self->invSlotGraphicId[i] = -1;
        }
        self->objOps = RSCACHE_CALLOC(5, sizeof(char*));
        assert(self->objOps);
        for( int i = 0; i < 5; i++ )
        {
            char* op = component_read_jstring(buf);
            if( op && op[0] != '\0' )
            {
                self->objOps[i] = op;
                self->clickMask |= (int32_t)(1u << (i + 23));
            }
            else
            {
                RSCACHE_FREE(op);
                self->objOps[i] = NULL;
            }
        }
    }
    if( self->type == 3 )
        self->fill = (g1(buf) == 1);

    if( self->type == 4 || self->type == 1 )
    {
        self->textHorizontalAlignment = g1(buf);
        self->textVerticalAlignment = g1(buf);
        self->textLineHeight = g1(buf);
        self->textFont = g2_12(buf);
        if( self->textFont == 65535 )
            self->textFont = -1;
        self->textShadow = (g1(buf) == 1);
    }
    if( self->type == 4 )
    {
        RSCACHE_FREE(self->text);
        self->text = component_read_jstring(buf);
        RSCACHE_FREE(self->activeText);
        self->activeText = component_read_jstring(buf);
    }
    if( self->type == 1 || self->type == 3 || self->type == 4 )
        self->color = (int32_t)g4_1234(buf);

    if( self->type == 3 || self->type == 4 )
    {
        self->activeColour = (int32_t)g4_1234(buf);
        self->overColour = (int32_t)g4_1234(buf);
        self->activeOverColour = (int32_t)g4_1234(buf);
    }
    if( self->type == 5 )
    {
        self->graphic = (int32_t)g4_1234(buf);
        self->activeGraphic = (int32_t)g4_1234(buf);
    }
    if( self->type == 6 )
    {
        self->modelType = 1;
        self->anInt5909 = 1;
        self->modelId = model_get(buf);
        self->activeModelId = model_get(buf);
        self->modelSeqId = g2_12(buf);
        if( self->modelSeqId == 65535 )
            self->modelSeqId = -1;
        self->activeAnimId = g2_12(buf);
        if( self->activeAnimId == 65535 )
            self->activeAnimId = -1;
        self->modelZoom = g2_12(buf);
        self->modelXAngle = g2_12(buf);
        self->modelYAngle = g2_12(buf);
    }
    if( self->type == 7 )
    {
        self->heightMode = 3;
        self->widthMode = 3;
        if( !component_if1_grid_alloc(self, buf) )
            return;

        self->textHorizontalAlignment = g1(buf);
        self->textFont = g2_12(buf);
        if( self->textFont == 65535 )
            self->textFont = -1;
        self->textShadow = (g1(buf) == 1);
        self->color = (int32_t)g4_1234(buf);
        self->marginX = g2s_12(buf);
        self->marginY = g2s_12(buf);

        int32_t local729 = g1(buf);
        if( local729 == 1 )
            self->clickMask |= 0x40000000;

        self->objOps = RSCACHE_CALLOC(5, sizeof(char*));
        assert(self->objOps);
        for( int i = 0; i < 5; i++ )
        {
            char* op = component_read_jstring(buf);
            if( op && op[0] != '\0' )
            {
                self->objOps[i] = op;
                self->clickMask |= (int32_t)(1u << (i + 23));
            }
            else
            {
                RSCACHE_FREE(op);
                self->objOps[i] = NULL;
            }
        }
    }
    if( self->type == 8 )
    {
        RSCACHE_FREE(self->text);
        self->text = component_read_jstring(buf);
    }

    if( self->buttonType == 2 || self->type == 2 )
    {
        RSCACHE_FREE(self->targetVerb);
        self->targetVerb = component_read_jstring(buf);
        RSCACHE_FREE(self->targetText);
        self->targetText = component_read_jstring(buf);
        int32_t local808 = g2_12(buf) & 0x3F;
        self->clickMask |= local808 << 11;
    }
    if( self->buttonType == 1 || self->buttonType == 4 || self->buttonType == 5 ||
        self->buttonType == 6 )
    {
        RSCACHE_FREE(self->option);
        self->option = component_read_jstring(buf);
        if( !self->option || self->option[0] == '\0' )
        {
            RSCACHE_FREE(self->option);
            self->optionFromDefault = true;
            if( self->buttonType == 1 )
                self->option = RSCache_Strdup(k_component_option_ok);
            else if( self->buttonType == 4 || self->buttonType == 5 )
                self->option = RSCache_Strdup(k_component_option_select);
            else
                self->option = RSCache_Strdup(k_component_option_continue);
        }
    }
    if( self->buttonType == 1 || self->buttonType == 4 || self->buttonType == 5 )
        self->clickMask |= 0x400000;
    if( self->buttonType == 6 )
        self->clickMask |= 0x1;

    self->serverActiveProperties.events = self->clickMask;
    self->serverActiveProperties.targetMask = -1;
}

static void
component_if3_hook_get(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf,
    struct RSCache_Dat2ComponentScriptVar** out,
    int32_t* outLen)
{
    bool hookFlag = false;
    *out = component_read_arguments(buf, outLen, &hookFlag);
    if( hookFlag )
        self->hasHook = true;
}

/*
 * RS2 (634/643) IF3 widget.
 *
 * A different *shape* from the OldSchool layout, not a field-width variation, so
 * it is its own function rather than a gate inside the OSRS one. Ported from the
 * 634 client (`Class46.method433`, ~/Documents/git_repos/634-client) and
 * cross-read against Void's server-side decoder (`InterfaceDecoderFull.kt`,
 * ~/Documents/git_repos/Void_RS2011Server). Where the two disagree the client
 * wins — Void mislabels the type-5 flag bits (it calls bit 1 "imageRepeat"; the
 * client's draw path tiles on bit 0).
 *
 * Field-by-field diff and the source for each decision:
 * docs/archive/2026-07/RS2_634_CLIENT_REFERENCES.md section 2.
 *
 * Everything the OldSchool layout lacks:
 *
 *   - the leading byte is a *version*, not a bare 255 marker. 255 means -1, which
 *     is what every file in a 634-era cache carries; a non-negative version adds
 *     fields in six places (marked `version >= 0` below) and is decoded here so
 *     that a cache which does use it cannot silently desync.
 *   - `type` bit 7 flags a trailing string.
 *   - type 4 carries a transparency byte after its colour.
 *   - type 6 is entirely different: a flag byte selects which of two viewport
 *     blocks follows, and there is no orthographic/zoom-mode tail.
 *   - a key-binding table sits between the click mask and the name.
 *   - the byte before the ops is a nibble pair: op count low, cursor count high.
 *   - an option-override string sits between the ops and the drag fields.
 *   - three shorts follow the target verb whenever the click mask has any of the
 *     seven "target" bits set. This is the block whose absence left every
 *     type-0 widget in iface 548 six bytes short.
 *   - 20 hooks and 5 trigger tables, against OldSchool's 18 and 3. The extra pairs
 *     are varc and varcstr, appended after the OldSchool set.
 */
static void
component_if3_rs2_get(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    self->if3 = true;

    int32_t version = g1(buf);
    if( version == 255 )
        version = -1;
    self->rs2VersionedIf3 = version >= 0;

    self->type = g1(buf);
    if( (self->type & 0x80) != 0 )
    {
        self->type &= 0x7F;
        /* Unused by the client beyond being stored; read to stay aligned. */
        RSCACHE_FREE(self->pauseText);
        self->pauseText = component_read_jstring(buf);
    }

    self->clientCode = g2_12(buf);
    self->baseX = g2s_12(buf);
    self->baseY = g2s_12(buf);
    self->baseWidth = g2_12(buf);
    self->baseHeight = g2_12(buf);

    self->widthMode = g1s(buf);
    self->heightMode = g1s(buf);
    self->xMode = g1s(buf);
    self->yMode = g1s(buf);

    self->layer = g2_12(buf);
    if( self->layer == 65535 )
        self->layer = -1;
    else
        self->layer += self->id & (int32_t)0xFFFF0000u;

    {
        int32_t flags = g1(buf);
        if( version >= 0 )
            self->noClickThrough = (flags & 0x2) != 0;
        self->hidden = (flags & 0x1) != 0;
    }

    if( self->type == 0 )
    {
        self->scrollWidth = g2_12(buf);
        self->scrollHeight = g2_12(buf);
        if( version < 0 )
            self->noClickThrough = (g1(buf) == 1);
    }
    if( self->type == 5 )
    {
        self->graphic = (int32_t)g4_1234(buf);
        self->angle = (int32_t)g2_12(buf);
        {
            uint8_t flags = (uint8_t)g1(buf);
            self->tiled = (flags & 0x1) != 0;
            self->alpha = (flags & 0x2) != 0;
        }
        self->transparency = g1(buf);
        self->outline = g1(buf);
        self->graphicShadow = (int32_t)g4_1234(buf);
        /* Row swap first, then the in-row swap: vertical, then horizontal
         * (Class207.method1514 / method1518). */
        self->verticalFlip = (g1(buf) == 1);
        self->horizontalFlip = (g1(buf) == 1);
        self->color = (int32_t)g4_1234(buf);
    }
    if( self->type == 6 )
    {
        self->modelType = 1;
        /* The live 727 client widens model/font/sequence references only for
         * interfaces added after archive 1144 (IComponentDefinitions.decode,
         * `ihash >> 16 > 1144`).  This is a transition inside one cache, not a
         * cache-wide revision gate: reading interface 1285's model 70127 as a
         * u16 produced 32769 and shifted its complete type-6 viewport block.
         * BigSmart owns its own -1 sentinel; the older u16 form uses 65535. */
        if( (self->id >> 16) > 1144 )
            self->modelId = gsmart2or4null(buf);
        else
        {
            self->modelId = g2_12(buf);
            if( self->modelId == 65535 )
                self->modelId = -1;
        }

        int32_t model_flags = g1(buf);
        bool has_viewport = (model_flags & 0x1) != 0;
        bool has_centred_viewport = (model_flags & 0x2) != 0;
        self->rs2ModelViewport = (uint8_t)(model_flags & 0x3);
        self->aBoolean411 = (model_flags & 0x4) != 0; /* animated */
        self->modelOrthographic = (model_flags & 0x8) != 0; /* ignores the z-buffer */

        if( has_viewport )
        {
            self->modelXOffset = g2s_12(buf);
            self->modelYOffset = g2s_12(buf);
            self->modelXAngle = g2_12(buf);
            self->modelZAngle = g2_12(buf);
            self->modelYAngle = g2_12(buf);
            self->modelZoom = g2_12(buf);
        }
        else if( has_centred_viewport )
        {
            self->modelXOffset = g2s_12(buf);
            self->modelYOffset = g2s_12(buf);
            self->anInt5907 = g2s_12(buf); /* z offset */
            self->modelXAngle = g2_12(buf);
            self->modelZAngle = g2_12(buf);
            self->modelYAngle = g2_12(buf);
            self->modelZoom = g2s_12(buf);
        }

        if( (self->id >> 16) > 1144 )
            self->modelSeqId = gsmart2or4null(buf);
        else
        {
            self->modelSeqId = g2_12(buf);
            if( self->modelSeqId == 65535 )
                self->modelSeqId = -1;
        }
        if( self->widthMode != 0 )
            self->anInt5957 = g2_12(buf);
        if( self->heightMode != 0 )
            self->anInt5920 = g2_12(buf);
    }
    if( self->type == 4 )
    {
        if( (self->id >> 16) > 1144 )
            self->textFont = gsmart2or4null(buf);
        else
        {
            self->textFont = g2_12(buf);
            if( self->textFont == 65535 )
                self->textFont = -1;
        }
        RSCACHE_FREE(self->text);
        self->text = component_read_jstring(buf);
        self->textLineHeight = g1(buf);
        self->textHorizontalAlignment = g1(buf);
        self->textVerticalAlignment = g1(buf);
        self->textShadow = (g1(buf) == 1);
        self->color = (int32_t)g4_1234(buf);
        self->transparency = g1(buf);
        if( version >= 0 )
            self->anInt5921 = g1(buf);
    }
    if( self->type == 3 )
    {
        self->color = (int32_t)g4_1234(buf);
        self->fill = (g1(buf) == 1);
        self->transparency = g1(buf);
    }
    if( self->type == 9 )
    {
        self->lineWidth = g1(buf);
        self->color = (int32_t)g4_1234(buf);
        self->lineDirection = (g1(buf) == 1);
    }

    self->clickMask = g3_123(buf);

    /* Key bindings: a chain of (index nibble, 12-bit modifier, repeat, key code)
     * records terminated by a zero lead byte. The lead byte doubles as the high
     * nibble of the index and the high bits of the modifier, so the terminator
     * check has to happen on the *next* lead byte, not on a count. */
    {
        int32_t lead = g1(buf);
        if( lead != 0 )
        {
            for( ; lead != 0; lead = g1(buf) )
            {
                int32_t slot = (lead >> 4) - 1;
                int32_t modifier = ((lead << 8) | g1(buf)) & 0xFFF;
                if( modifier == 4095 )
                    modifier = -1;
                int8_t repeat = (int8_t)g1(buf);
                int8_t code = (int8_t)g1(buf);
                if( slot >= 0 && slot < 10 )
                {
                    self->if3SlotCursorOrKey[slot] = modifier;
                    self->if3SlotPackedA[slot] = repeat;
                    self->if3SlotPackedB[slot] = code;
                    self->if3KeySlotMask |= (uint16_t)(1u << slot);
                }
            }
        }
    }

    RSCACHE_FREE(self->name);
    self->name = component_read_jstring(buf);

    {
        int32_t nibbles = g1(buf);
        int32_t op_count = nibbles & 0xF;
        int32_t cursor_count = nibbles >> 4;

        if( op_count > 0 )
        {
            if( self->ops )
            {
                for( int32_t i = 0; i < self->opsLen; i++ )
                    RSCACHE_FREE(self->ops[i]);
                RSCACHE_FREE(self->ops);
            }
            self->opsLen = op_count;
            self->ops = RSCACHE_CALLOC((size_t)op_count, sizeof(char*));
            assert(self->ops);
            for( int32_t i = 0; i < op_count; i++ )
                self->ops[i] = component_read_jstring(buf);
        }

        /* Cursor overrides are stored sparsely: a slot index then the cursor id,
         * at most twice, with every lower slot left at -1. */
        if( cursor_count > 0 )
        {
            int32_t slot = g1(buf);
            RSCACHE_FREE(self->opCursors);
            self->opCursorsLen = slot + 1;
            self->opCursors = RSCACHE_MALLOC(sizeof(int32_t) * (size_t)self->opCursorsLen);
            assert(self->opCursors);
            for( int32_t i = 0; i < self->opCursorsLen; i++ )
                self->opCursors[i] = -1;
            self->opCursors[slot] = g2_12(buf);
        }
        if( cursor_count > 1 )
        {
            int32_t slot = g1(buf);
            int32_t cursor = g2_12(buf);
            if( self->opCursors && slot >= 0 && slot < self->opCursorsLen )
                self->opCursors[slot] = cursor;
        }
    }

    RSCACHE_FREE(self->opBase);
    self->opBase = component_read_jstring(buf);
    if( self->opBase[0] == '\0' )
    {
        RSCACHE_FREE(self->opBase);
        self->opBase = NULL;
    }

    self->dragDeadZone = (uint8_t)g1(buf);
    self->dragDeadTime = (uint8_t)g1(buf);
    self->dragRender = (g1(buf) == 1);

    RSCACHE_FREE(self->targetVerb);
    self->targetVerb = component_read_jstring(buf);

    /* The seven target bits (clickMask >> 11 & 0x7F) gate a target-mask triplet.
     * Missing it left every widget carrying one six bytes short of its file. */
    if( ((self->clickMask >> 11) & 0x7F) != 0 )
    {
        int32_t target_mask = g2_12(buf);
        if( target_mask == 65535 )
            target_mask = -1;
        self->serverActiveProperties.targetMask = target_mask;
        self->anInt5930 = g2_12(buf);
        if( self->anInt5930 == 65535 )
            self->anInt5930 = -1;
        self->anInt5890 = g2_12(buf);
        if( self->anInt5890 == 65535 )
            self->anInt5890 = -1;
    }

    if( version >= 0 )
    {
        self->anInt5909 = g2_12(buf);
        if( self->anInt5909 == 65535 )
            self->anInt5909 = -1;
    }

    self->serverActiveProperties.events = self->clickMask;

    if( version >= 0 )
    {
        /* Two id-keyed side tables (int-valued, then string-valued) the client
         * stashes in a hashmap. Nothing here consumes them; read to stay aligned. */
        int32_t count = g1(buf);
        for( int32_t i = 0; i < count; i++ )
        {
            g3_123(buf);
            g4_1234(buf);
        }
        count = g1(buf);
        for( int32_t i = 0; i < count; i++ )
        {
            g3_123(buf);
            RSCACHE_FREE(component_read_jstring(buf));
        }
    }

    component_if3_hook_get(self, buf, &self->onLoad, &self->onLoadLen);
    component_if3_hook_get(self, buf, &self->onMouseOver, &self->onMouseOverLen);
    component_if3_hook_get(self, buf, &self->onMouseLeave, &self->onMouseLeaveLen);
    component_if3_hook_get(self, buf, &self->onTargetLeave, &self->onTargetLeaveLen);
    component_if3_hook_get(self, buf, &self->onTargetEnter, &self->onTargetEnterLen);
    component_if3_hook_get(self, buf, &self->onVarpTransmit, &self->onVarpTransmitLen);
    component_if3_hook_get(self, buf, &self->onInvTransmit, &self->onInvTransmitLen);
    component_if3_hook_get(self, buf, &self->onStatTransmit, &self->onStatTransmitLen);
    component_if3_hook_get(self, buf, &self->onTimer, &self->onTimerLen);
    component_if3_hook_get(self, buf, &self->onOp, &self->onOpLen);
    if( version >= 0 )
    {
        struct RSCache_Dat2ComponentScriptVar* extra = NULL;
        int32_t extra_len = 0;
        component_if3_hook_get(self, buf, &extra, &extra_len);
        component_free_script_vars(extra, extra_len);
    }
    component_if3_hook_get(self, buf, &self->onMouseRepeat, &self->onMouseRepeatLen);
    component_if3_hook_get(self, buf, &self->onClick, &self->onClickLen);
    component_if3_hook_get(self, buf, &self->onClickRepeat, &self->onClickRepeatLen);
    component_if3_hook_get(self, buf, &self->onRelease, &self->onReleaseLen);
    component_if3_hook_get(self, buf, &self->onHold, &self->onHoldLen);
    component_if3_hook_get(self, buf, &self->onDrag, &self->onDragLen);
    component_if3_hook_get(self, buf, &self->onDragComplete, &self->onDragCompleteLen);
    component_if3_hook_get(self, buf, &self->onScrollWheel, &self->onScrollWheelLen);
    component_if3_hook_get(self, buf, &self->onVarcTransmit, &self->onVarcTransmitLen);
    component_if3_hook_get(self, buf, &self->onVarcstrTransmit, &self->onVarcstrTransmitLen);

    self->varpTriggers = component_read_triggers(buf, &self->varpTriggersLen);
    self->inventoryTriggers = component_read_triggers(buf, &self->inventoryTriggersLen);
    self->statTriggers = component_read_triggers(buf, &self->statTriggersLen);
    self->varcTriggers = component_read_triggers(buf, &self->varcTriggersLen);
    self->varcstrTriggers = component_read_triggers(buf, &self->varcstrTriggersLen);
}

/* OldSchool IF3: `model_get` reads type 6's model id. */
/* The OldSchool IF3 record from the click mask on -- name, ops, drag,
 * target verb, the 18 hooks and the three transmit lists. One layout for
 * every OldSchool IF3 form, the launch build's included. */
static void
component_if3_osrs_tail_get(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    self->clickMask = g3_123(buf);
    RSCACHE_FREE(self->name);
    self->name = component_read_jstring(buf);

    int32_t actionCount = g1(buf);
    if( actionCount > 0 )
    {
        if( self->ops )
        {
            for( int32_t i = 0; i < self->opsLen; i++ )
                RSCACHE_FREE(self->ops[i]);
            RSCACHE_FREE(self->ops);
        }
        self->opsLen = actionCount;
        self->ops = RSCACHE_CALLOC((size_t)actionCount, sizeof(char*));
        assert(self->ops);
        for( int32_t i = 0; i < actionCount; i++ )
            self->ops[i] = component_read_jstring(buf);
    }

    self->dragDeadZone = (uint8_t)g1(buf);
    self->dragDeadTime = (uint8_t)g1(buf);
    self->dragRender = (g1(buf) == 1);

    RSCACHE_FREE(self->targetVerb);
    self->targetVerb = component_read_jstring(buf);

    self->serverActiveProperties.events = self->clickMask;
    self->serverActiveProperties.targetMask = -1;

    component_if3_hook_get(self, buf, &self->onLoad, &self->onLoadLen);
    component_if3_hook_get(self, buf, &self->onMouseOver, &self->onMouseOverLen);
    component_if3_hook_get(self, buf, &self->onMouseLeave, &self->onMouseLeaveLen);
    component_if3_hook_get(self, buf, &self->onTargetLeave, &self->onTargetLeaveLen);
    component_if3_hook_get(self, buf, &self->onTargetEnter, &self->onTargetEnterLen);
    component_if3_hook_get(self, buf, &self->onVarpTransmit, &self->onVarpTransmitLen);
    component_if3_hook_get(self, buf, &self->onInvTransmit, &self->onInvTransmitLen);
    component_if3_hook_get(self, buf, &self->onStatTransmit, &self->onStatTransmitLen);
    component_if3_hook_get(self, buf, &self->onTimer, &self->onTimerLen);
    component_if3_hook_get(self, buf, &self->onOp, &self->onOpLen);
    component_if3_hook_get(self, buf, &self->onMouseRepeat, &self->onMouseRepeatLen);
    component_if3_hook_get(self, buf, &self->onClick, &self->onClickLen);
    component_if3_hook_get(self, buf, &self->onClickRepeat, &self->onClickRepeatLen);
    component_if3_hook_get(self, buf, &self->onRelease, &self->onReleaseLen);
    component_if3_hook_get(self, buf, &self->onHold, &self->onHoldLen);
    component_if3_hook_get(self, buf, &self->onDrag, &self->onDragLen);
    component_if3_hook_get(self, buf, &self->onDragComplete, &self->onDragCompleteLen);
    component_if3_hook_get(self, buf, &self->onScrollWheel, &self->onScrollWheelLen);

    self->varpTriggers = component_read_triggers(buf, &self->varpTriggersLen);
    self->inventoryTriggers = component_read_triggers(buf, &self->inventoryTriggersLen);
    self->statTriggers = component_read_triggers(buf, &self->statTriggersLen);
}

static void
component_if3_osrs_get(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf,
    int32_t (*model_get)(struct RSCache_Buffer*))
{

    self->if3 = true;
    g1(buf); // Skips the 255 marker

    self->type = g1(buf);
    self->clientCode = g2_12(buf);
    self->baseX = g2s_12(buf);
    self->baseY = g2s_12(buf);
    if( self->type == 9 )
    {
        self->baseWidth = g2s_12(buf);
        self->baseHeight = g2s_12(buf);
    }
    else
    {
        self->baseWidth = g2_12(buf);
        self->baseHeight = g2_12(buf);
    }

    self->widthMode = g1s(buf);
    self->heightMode = g1s(buf);
    self->xMode = g1s(buf);
    self->yMode = g1s(buf);

    self->layer = g2_12(buf);
    if( self->layer == 65535 )
        self->layer = -1;
    else
        self->layer += self->id & (int32_t)0xFFFF0000u;

    self->hidden = (g1(buf) == 1);

    if( self->type == 0 )
    {
        self->scrollWidth = g2_12(buf);
        self->scrollHeight = g2_12(buf);
        self->noClickThrough = (g1(buf) == 1);
    }
    if( self->type == 5 )
    {
        self->graphic = (int32_t)g4_1234(buf);
        self->angle = (int32_t)g2_12(buf);
        {
            uint8_t flags = (uint8_t)g1(buf);
            self->alpha = (flags & 0x2) != 0;
            self->tiled = (flags & 0x1) != 0;
        }
        self->transparency = g1(buf);
        self->outline = g1(buf);
        self->graphicShadow = (int32_t)g4_1234(buf);
        self->verticalFlip = (g1(buf) == 1);
        self->horizontalFlip = (g1(buf) == 1);
    }
    if( self->type == 6 )
    {
        self->modelType = 1;
        self->modelId = model_get(buf);
        self->modelXOffset = g2s_12(buf);
        self->modelYOffset = g2s_12(buf);
        self->modelXAngle = g2_12(buf);
        self->modelYAngle = g2_12(buf);
        self->modelZAngle = g2_12(buf);
        self->modelZoom = g2_12(buf);
        self->modelSeqId = g2_12(buf);
        if( self->modelSeqId == 65535 )
            self->modelSeqId = -1;
        self->modelOrthographic = (g1(buf) == 1);
        self->aShort50 = (int16_t)g2_12(buf);
        /* OSRS: both override shorts are present whenever either size
         * mode is dynamic — cache data has wm=1,hm=0 files carrying both
         * (e.g. interface 272 file 4); gating the second on heightMode
         * misaligns the rest of the file. */
        if( self->widthMode != 0 || self->heightMode != 0 )
        {
            self->anInt5957 = g2_12(buf);
            self->anInt5920 = g2_12(buf);
        }
    }
    if( self->type == 4 )
    {
        self->textFont = g2_12(buf);
        if( self->textFont == 65535 )
            self->textFont = -1;
        RSCACHE_FREE(self->text);
        self->text = component_read_jstring(buf);
        self->textLineHeight = g1(buf);
        self->textHorizontalAlignment = g1(buf);
        self->textVerticalAlignment = g1(buf);
        self->textShadow = (g1(buf) == 1);
        self->color = (int32_t)g4_1234(buf);
    }
    if( self->type == 3 )
    {
        self->color = (int32_t)g4_1234(buf);
        self->fill = (g1(buf) == 1);
        self->transparency = g1(buf);
    }
    if( self->type == 9 )
    {
        self->lineWidth = g1(buf);
        self->color = (int32_t)g4_1234(buf);
        self->lineDirection = (g1(buf) == 1);
    }

    component_if3_osrs_tail_get(self, buf);
}

/* ---- IF1 encode --------------------------------------------------------- */

/** Inverse of component_read_jstring: NUL-terminated, and a NULL string is an empty one —
 *  which is what the decoder produces for an empty field, so they agree. */
static void
component_write_jstring(
    struct RSCache_Buffer* buf,
    const char* str)
{
    pjstr(buf, str ? str : "");
}

/**
 * Encode an IF1 component — the inverse of RSCache_Dat2ComponentDecodeIf1.
 *
 * Harder than IF3 in one way that is worth naming: several stream bytes are not
 * *stored*, they are folded into `clickMask` on the way in. Those are recovered by
 * reading the bit back out, which works because each one owns a distinct bit:
 *
 *   type 2   four flag bytes -> 0x10000000, 0x40000000, INT32_MIN, 0x20000000
 *   type 2/7 an op string present -> bit (23 + i)
 *   type 7   one flag byte -> 0x40000000
 *   button 2 a 6-bit field -> bits 11..16
 *
 * Two things genuinely cannot come back, and both are recorded rather than
 * papered over:
 *
 *   - **type 1 discards three bytes** (`g2_12` then `g1`) without storing them, so
 *     they re-encode as zeros. Same class as the lossy config decoders in
 *     EXCEPTIONS.md B2.
 *   - **an empty `option` decodes to a default** ("Ok" / "Select" / "Continue")
 *     by button type, so an absent option and one that literally says "Ok" are
 *     the same state afterwards. This writes the empty string whenever the value
 *     equals the default its button type would have produced, because that is
 *     what the caches actually contain — measured, not assumed.
 */
static void
component_if1_write(
    const struct RSCache_Dat2Component* self,
    void (*model_put)(struct RSCache_Buffer*, int32_t),
    struct RSCache_Buffer* b)
{

    p1(b, self->type);
    p1(b, self->buttonType);
    p2_12(b, self->clientCode);
    p2s_12(b, self->baseX);
    p2s_12(b, self->baseY);
    p2_12(b, self->baseWidth);
    p2_12(b, self->baseHeight);
    p1(b, self->transparency);

    if( self->layer == -1 )
        p2_12(b, 65535);
    else
        p2_12(b, (self->layer - (self->id & (int32_t)0xFFFF0000u)) & 0xFFFF);
    p2_12(b, self->linkedComponentId == -1 ? 65535 : self->linkedComponentId);

    p1(b, self->cs1ComparisonLen);
    for( int32_t i = 0; i < self->cs1ComparisonLen; i++ )
    {
        p1(b, self->cs1ComparisonOpcodes[i]);
        p2_12(b, self->cs1ComparisonOperands[i]);
    }

    p1(b, self->cs1ScriptsLen);
    for( int32_t i = 0; i < self->cs1ScriptsLen; i++ )
    {
        int32_t op_count = self->cs1ScriptsLengths[i];
        p2_12(b, op_count);
        for( int32_t j = 0; j < op_count; j++ )
        {
            int32_t value = self->cs1Scripts[i][j];
            p2_12(b, value == -1 ? 65535 : value);
        }
    }

    if( self->type == 0 )
    {
        p2_12(b, self->scrollHeight);
        p1(b, self->hidden ? 1 : 0);
    }
    if( self->type == 1 )
    {
        /* Read and discarded on the way in — see the note above. */
        p2_12(b, 0);
        p1(b, 0);
    }
    if( self->type == 2 )
    {
        p1(b, (self->clickMask & 0x10000000) ? 1 : 0);
        p1(b, (self->clickMask & 0x40000000) ? 1 : 0);
        p1(b, (self->clickMask & INT32_MIN) ? 1 : 0);
        p1(b, (self->clickMask & 0x20000000) ? 1 : 0);
        p1(b, self->marginX);
        p1(b, self->marginY);
        for( int i = 0; i < 20; i++ )
        {
            /* The flag says "this slot has an offset block"; the decoder marks an
             * absent one by leaving the graphic id at -1. */
            bool present = self->invSlotPresent[i] != 0;
            p1(b, present ? 1 : 0);
            if( present )
            {
                p2s_12(b, self->invSlotOffsetX[i]);
                p2s_12(b, self->invSlotOffsetY[i]);
                p4_1234(b, self->invSlotGraphicId[i]);
            }
        }
        for( int i = 0; i < 5; i++ )
            component_write_jstring(b, self->objOps ? self->objOps[i] : NULL);
    }
    if( self->type == 3 )
        p1(b, self->fill ? 1 : 0);

    if( self->type == 4 || self->type == 1 )
    {
        p1(b, self->textHorizontalAlignment);
        p1(b, self->textVerticalAlignment);
        p1(b, self->textLineHeight);
        p2_12(b, self->textFont == -1 ? 65535 : self->textFont);
        p1(b, self->textShadow ? 1 : 0);
    }
    if( self->type == 4 )
    {
        component_write_jstring(b, self->text);
        component_write_jstring(b, self->activeText);
    }
    if( self->type == 1 || self->type == 3 || self->type == 4 )
        p4_1234(b, self->color);
    if( self->type == 3 || self->type == 4 )
    {
        p4_1234(b, self->activeColour);
        p4_1234(b, self->overColour);
        p4_1234(b, self->activeOverColour);
    }
    if( self->type == 5 )
    {
        p4_1234(b, self->graphic);
        p4_1234(b, self->activeGraphic);
    }
    if( self->type == 6 )
    {
        model_put(b, self->modelId);
        model_put(b, self->activeModelId);
        p2_12(b, self->modelSeqId == -1 ? 65535 : self->modelSeqId);
        p2_12(b, self->activeAnimId == -1 ? 65535 : self->activeAnimId);
        p2_12(b, self->modelZoom);
        p2_12(b, self->modelXAngle);
        p2_12(b, self->modelYAngle);
    }
    if( self->type == 7 )
    {
        p1(b, self->textHorizontalAlignment);
        p2_12(b, self->textFont == -1 ? 65535 : self->textFont);
        p1(b, self->textShadow ? 1 : 0);
        p4_1234(b, self->color);
        p2s_12(b, self->marginX);
        p2s_12(b, self->marginY);
        p1(b, (self->clickMask & 0x40000000) ? 1 : 0);
        for( int i = 0; i < 5; i++ )
            component_write_jstring(b, self->objOps ? self->objOps[i] : NULL);
    }
    if( self->type == 8 )
        component_write_jstring(b, self->text);

    if( self->buttonType == 2 || self->type == 2 )
    {
        component_write_jstring(b, self->targetVerb);
        component_write_jstring(b, self->targetText);
        p2_12(b, (self->clickMask >> 11) & 0x3F);
    }
    if( self->buttonType == 1 || self->buttonType == 4 || self->buttonType == 5 ||
        self->buttonType == 6 )
    {
        /* The wire said what it said: `optionFromDefault` is the only thing that
         * can tell an empty option from one spelling out its own default. */
        component_write_jstring(b, self->optionFromDefault ? "" : self->option);
    }

}

/* ---- IF3 encode --------------------------------------------------------- */

static void
component_write_arguments(
    struct RSCache_Buffer* buf,
    const struct RSCache_Dat2ComponentScriptVar* args,
    int32_t len)
{
    /* null-sentinel: NULL is the absent list, encoded as a zero count */
    if( !args || len <= 0 )
    {
        p1(buf, 0);
        return;
    }
    p1(buf, len);
    for( int32_t i = 0; i < len; i++ )
    {
        if( args[i].type == RSCACHE_DAT2_COMPONENT_SCRIPT_VAR_INT )
        {
            p1(buf, 0);
            p4_1234(buf, args[i].value.i);
        }
        else
        {
            /* Any non-zero type byte selects the string branch on read; 1 is the
             * canonical spelling and the only one the corpus carries. */
            p1(buf, 1);
            component_write_jstring(buf, args[i].value.s);
        }
    }
}

static void
component_write_triggers(
    struct RSCache_Buffer* buf,
    const int32_t* triggers,
    int32_t len)
{
    /* null-sentinel: NULL is the absent list, encoded as a zero count */
    if( !triggers || len <= 0 )
    {
        p1(buf, 0);
        return;
    }
    p1(buf, len);
    for( int32_t i = 0; i < len; i++ )
        p4_1234(buf, triggers[i]);
}

static uint32_t
component_arguments_bound(
    const struct RSCache_Dat2ComponentScriptVar* args,
    int32_t len)
{
    uint32_t bound = 1;
    for( int32_t i = 0; i < len && args; i++ )
    {
        bound += 1;
        if( args[i].type == RSCACHE_DAT2_COMPONENT_SCRIPT_VAR_INT )
            bound += 4;
        else
            bound += (uint32_t)(args[i].value.s ? strlen(args[i].value.s) : 0) + 1;
    }
    return bound;
}

/* A u16 id whose -1 is spelled 65535 (65535 itself would read back as -1:
 * component_rs2_can_carry refuses it). */
static void
component_u16_or_none_put(
    struct RSCache_Buffer* b,
    int32_t id)
{
    p2_12(b, id == -1 ? 65535 : id);
}

/* RS2 type 6 / 4 ids: BigSmart past interface 1144, else u16 (the decoder's
 * `ihash >> 16 > 1144`, data in the component's own id). */
static void
component_rs2_ref_put(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b,
    int32_t id)
{
    if( (self->id >> 16) > 1144 )
        psmart2or4null(b, id);
    else
        component_u16_or_none_put(b, id);
}

static bool
component_rs2_u16_ok(int32_t id)
{
    return id != 65535;
}

/* The second cursor override the RS2 wire can state: the one slot below the
 * last that is not -1. Returns its index, -1 for none, or -2 when there are
 * two or more (the wire carries at most two overrides). */
static int32_t
component_rs2_second_cursor(const struct RSCache_Dat2Component* self)
{
    int32_t found = -1;
    for( int32_t i = 0; i + 1 < self->opCursorsLen; i++ )
    {
        if( self->opCursors[i] == -1 )
            continue;
        if( found >= 0 )
            return -2;
        found = i;
    }
    return found;
}

/*
 * What the RS2 IF3 shape cannot carry and the fits probe cannot see (the
 * writers' widths catch the rest). A record the decoder accepted whole passes
 * unless it was versioned.
 */
static bool
component_rs2_can_carry(const struct RSCache_Dat2Component* self)
{
    if( !self->if3 )
        return true; /* IF1: the OldSchool u16 body, every field width-checked */
    if( self->rs2VersionedIf3 )
        return false;
    if( self->type < 0 || self->type > 0x7F )
        return false; /* bit 7 is the trailing-string flag */
    if( self->ops && self->opsLen > 15 )
        return false; /* a nibble */
    if( self->rs2ModelViewport > 0x3 )
        return false;
    bool narrow = (self->id >> 16) <= 1144;
    if( self->type == 6 && narrow &&
        (!component_rs2_u16_ok(self->modelId) || !component_rs2_u16_ok(self->modelSeqId)) )
        return false;
    if( self->type == 4 && narrow && !component_rs2_u16_ok(self->textFont) )
        return false;
    if( ((self->clickMask >> 11) & 0x7F) != 0 &&
        (!component_rs2_u16_ok(self->serverActiveProperties.targetMask) ||
         !component_rs2_u16_ok(self->anInt5930) || !component_rs2_u16_ok(self->anInt5890)) )
        return false;
    for( int slot = 0; slot < 10; slot++ )
    {
        int32_t m = self->if3SlotCursorOrKey[slot];
        if( (self->if3KeySlotMask & (1u << slot)) && (m < -1 || m > 4094) )
            return false; /* 12 bits, 4095 spells -1 */
    }
    if( self->if3KeySlotMask >> 10 )
        return false;
    if( self->opCursors && self->opCursorsLen > 0 )
    {
        if( self->opCursors[self->opCursorsLen - 1] == -1 )
            return false; /* the first override is the last slot */
        if( component_rs2_second_cursor(self) == -2 )
            return false;
    }
    return true;
}

/* The RS2 (634/643) IF3 layout: the inverse of component_if3_rs2_get for an
 * unversioned record (version byte 255). */
static void
component_if3_rs2_write(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b)
{
    p1(b, 255); /* version -1 */
    p1(b, self->type | (self->pauseText ? 0x80 : 0));
    if( self->pauseText )
        component_write_jstring(b, self->pauseText);

    p2_12(b, self->clientCode);
    p2s_12(b, self->baseX);
    p2s_12(b, self->baseY);
    p2_12(b, self->baseWidth);
    p2_12(b, self->baseHeight);
    p1s(b, self->widthMode);
    p1s(b, self->heightMode);
    p1s(b, self->xMode);
    p1s(b, self->yMode);

    if( self->layer == -1 )
        p2_12(b, 65535);
    else
        p2_12(b, (self->layer - (self->id & (int32_t)0xFFFF0000u)) & 0xFFFF);
    p1(b, self->hidden ? 1 : 0);

    if( self->type == 0 )
    {
        p2_12(b, self->scrollWidth);
        p2_12(b, self->scrollHeight);
        p1(b, self->noClickThrough ? 1 : 0);
    }
    if( self->type == 5 )
    {
        p4_1234(b, self->graphic);
        p2_12(b, self->angle);
        p1(b, (self->alpha ? 0x2 : 0) | (self->tiled ? 0x1 : 0));
        p1(b, self->transparency);
        p1(b, self->outline);
        p4_1234(b, self->graphicShadow);
        p1(b, self->verticalFlip ? 1 : 0);
        p1(b, self->horizontalFlip ? 1 : 0);
        p4_1234(b, self->color);
    }
    if( self->type == 6 )
    {
        component_rs2_ref_put(self, b, self->modelId);
        p1(b, self->rs2ModelViewport | (self->aBoolean411 ? 0x4 : 0) |
                  (self->modelOrthographic ? 0x8 : 0));
        if( self->rs2ModelViewport & 0x1 )
        {
            p2s_12(b, self->modelXOffset);
            p2s_12(b, self->modelYOffset);
            p2_12(b, self->modelXAngle);
            p2_12(b, self->modelZAngle);
            p2_12(b, self->modelYAngle);
            p2_12(b, self->modelZoom);
        }
        else if( self->rs2ModelViewport & 0x2 )
        {
            p2s_12(b, self->modelXOffset);
            p2s_12(b, self->modelYOffset);
            p2s_12(b, self->anInt5907);
            p2_12(b, self->modelXAngle);
            p2_12(b, self->modelZAngle);
            p2_12(b, self->modelYAngle);
            p2s_12(b, self->modelZoom);
        }
        component_rs2_ref_put(self, b, self->modelSeqId);
        if( self->widthMode != 0 )
            p2_12(b, self->anInt5957);
        if( self->heightMode != 0 )
            p2_12(b, self->anInt5920);
    }
    if( self->type == 4 )
    {
        component_rs2_ref_put(self, b, self->textFont);
        component_write_jstring(b, self->text);
        p1(b, self->textLineHeight);
        p1(b, self->textHorizontalAlignment);
        p1(b, self->textVerticalAlignment);
        p1(b, self->textShadow ? 1 : 0);
        p4_1234(b, self->color);
        p1(b, self->transparency);
    }
    if( self->type == 3 )
    {
        p4_1234(b, self->color);
        p1(b, self->fill ? 1 : 0);
        p1(b, self->transparency);
    }
    if( self->type == 9 )
    {
        p1(b, self->lineWidth);
        p4_1234(b, self->color);
        p1(b, self->lineDirection ? 1 : 0);
    }

    p3_123(b, self->clickMask);

    /* Key bindings, ascending slot: the lead byte is (slot + 1) in the high
     * nibble and the modifier's top four bits in the low; a zero lead ends. */
    for( int slot = 0; slot < 10; slot++ )
    {
        if( !(self->if3KeySlotMask & (1u << slot)) )
            continue;
        int32_t m = self->if3SlotCursorOrKey[slot] == -1 ? 4095 : self->if3SlotCursorOrKey[slot];
        p1(b, ((slot + 1) << 4) | ((m >> 8) & 0xF));
        p1(b, m & 0xFF);
        p1s(b, self->if3SlotPackedA[slot]);
        p1s(b, self->if3SlotPackedB[slot]);
    }
    p1(b, 0);

    component_write_jstring(b, self->name);

    int32_t op_count = self->ops ? self->opsLen : 0;
    bool has_cursor = self->opCursors && self->opCursorsLen > 0;
    int32_t second = has_cursor ? component_rs2_second_cursor(self) : -1;
    int32_t cursor_count = has_cursor ? (second >= 0 ? 2 : 1) : 0;
    p1(b, op_count | (cursor_count << 4));
    for( int32_t i = 0; i < op_count; i++ )
        component_write_jstring(b, self->ops[i]);
    if( cursor_count > 0 )
    {
        p1(b, self->opCursorsLen - 1);
        p2_12(b, self->opCursors[self->opCursorsLen - 1]);
    }
    if( cursor_count > 1 )
    {
        p1(b, second);
        p2_12(b, self->opCursors[second]);
    }

    component_write_jstring(b, self->opBase);
    p1(b, self->dragDeadZone);
    p1(b, self->dragDeadTime);
    p1(b, self->dragRender ? 1 : 0);
    component_write_jstring(b, self->targetVerb);
    if( ((self->clickMask >> 11) & 0x7F) != 0 )
    {
        component_u16_or_none_put(b, self->serverActiveProperties.targetMask);
        component_u16_or_none_put(b, self->anInt5930);
        component_u16_or_none_put(b, self->anInt5890);
    }

    component_write_arguments(b, self->onLoad, self->onLoadLen);
    component_write_arguments(b, self->onMouseOver, self->onMouseOverLen);
    component_write_arguments(b, self->onMouseLeave, self->onMouseLeaveLen);
    component_write_arguments(b, self->onTargetLeave, self->onTargetLeaveLen);
    component_write_arguments(b, self->onTargetEnter, self->onTargetEnterLen);
    component_write_arguments(b, self->onVarpTransmit, self->onVarpTransmitLen);
    component_write_arguments(b, self->onInvTransmit, self->onInvTransmitLen);
    component_write_arguments(b, self->onStatTransmit, self->onStatTransmitLen);
    component_write_arguments(b, self->onTimer, self->onTimerLen);
    component_write_arguments(b, self->onOp, self->onOpLen);
    component_write_arguments(b, self->onMouseRepeat, self->onMouseRepeatLen);
    component_write_arguments(b, self->onClick, self->onClickLen);
    component_write_arguments(b, self->onClickRepeat, self->onClickRepeatLen);
    component_write_arguments(b, self->onRelease, self->onReleaseLen);
    component_write_arguments(b, self->onHold, self->onHoldLen);
    component_write_arguments(b, self->onDrag, self->onDragLen);
    component_write_arguments(b, self->onDragComplete, self->onDragCompleteLen);
    component_write_arguments(b, self->onScrollWheel, self->onScrollWheelLen);
    component_write_arguments(b, self->onVarcTransmit, self->onVarcTransmitLen);
    component_write_arguments(b, self->onVarcstrTransmit, self->onVarcstrTransmitLen);

    component_write_triggers(b, self->varpTriggers, self->varpTriggersLen);
    component_write_triggers(b, self->inventoryTriggers, self->inventoryTriggersLen);
    component_write_triggers(b, self->statTriggers, self->statTriggersLen);
    component_write_triggers(b, self->varcTriggers, self->varcTriggersLen);
    component_write_triggers(b, self->varcstrTriggers, self->varcstrTriggersLen);
}

/* The OldSchool IF3 layout. */
/* Inverse of component_if3_osrs_tail_get. */
static void
component_if3_osrs_tail_write(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b)
{
    p3_123(b, self->clickMask);
    component_write_jstring(b, self->name);

    /* The decoder only allocates when the count is positive, so an all-NULL ops
     * array and an absent one are the same state and both write 0. */
    int32_t action_count = self->ops ? self->opsLen : 0;
    p1(b, action_count);
    for( int32_t i = 0; i < action_count; i++ )
        component_write_jstring(b, self->ops[i]);

    p1(b, self->dragDeadZone);
    p1(b, self->dragDeadTime);
    p1(b, self->dragRender ? 1 : 0);

    component_write_jstring(b, self->targetVerb);

    component_write_arguments(b, self->onLoad, self->onLoadLen);
    component_write_arguments(b, self->onMouseOver, self->onMouseOverLen);
    component_write_arguments(b, self->onMouseLeave, self->onMouseLeaveLen);
    component_write_arguments(b, self->onTargetLeave, self->onTargetLeaveLen);
    component_write_arguments(b, self->onTargetEnter, self->onTargetEnterLen);
    component_write_arguments(b, self->onVarpTransmit, self->onVarpTransmitLen);
    component_write_arguments(b, self->onInvTransmit, self->onInvTransmitLen);
    component_write_arguments(b, self->onStatTransmit, self->onStatTransmitLen);
    component_write_arguments(b, self->onTimer, self->onTimerLen);
    component_write_arguments(b, self->onOp, self->onOpLen);
    component_write_arguments(b, self->onMouseRepeat, self->onMouseRepeatLen);
    component_write_arguments(b, self->onClick, self->onClickLen);
    component_write_arguments(b, self->onClickRepeat, self->onClickRepeatLen);
    component_write_arguments(b, self->onRelease, self->onReleaseLen);
    component_write_arguments(b, self->onHold, self->onHoldLen);
    component_write_arguments(b, self->onDrag, self->onDragLen);
    component_write_arguments(b, self->onDragComplete, self->onDragCompleteLen);
    component_write_arguments(b, self->onScrollWheel, self->onScrollWheelLen);

    component_write_triggers(b, self->varpTriggers, self->varpTriggersLen);
    component_write_triggers(b, self->inventoryTriggers, self->inventoryTriggersLen);
    component_write_triggers(b, self->statTriggers, self->statTriggersLen);
}

static void
component_if3_write(
    const struct RSCache_Dat2Component* self,
    void (*model_put)(struct RSCache_Buffer*, int32_t),
    struct RSCache_Buffer* b)
{

    p1(b, 255); /* the IF3 marker the decoder skips */
    p1(b, self->type);
    p2_12(b, self->clientCode);
    p2s_12(b, self->baseX);
    p2s_12(b, self->baseY);
    /* A line (type 9) reads its extent signed. */
    if( self->type == 9 )
    {
        p2s_12(b, self->baseWidth);
        p2s_12(b, self->baseHeight);
    }
    else
    {
        p2_12(b, self->baseWidth);
        p2_12(b, self->baseHeight);
    }

    p1(b, (uint8_t)self->widthMode);
    p1(b, (uint8_t)self->heightMode);
    p1(b, (uint8_t)self->xMode);
    p1(b, (uint8_t)self->yMode);

    /* Stored relative to the owning interface; the decoder adds it back. */
    if( self->layer == -1 )
        p2_12(b, 65535);
    else
        p2_12(b, (self->layer - (self->id & (int32_t)0xFFFF0000u)) & 0xFFFF);

    p1(b, self->hidden ? 1 : 0);

    if( self->type == 0 )
    {
        p2_12(b, self->scrollWidth);
        p2_12(b, self->scrollHeight);
        p1(b, self->noClickThrough ? 1 : 0);
    }
    if( self->type == 5 )
    {
        p4_1234(b, self->graphic);
        p2_12(b, self->angle);
        p1(b, (self->alpha ? 0x2 : 0) | (self->tiled ? 0x1 : 0));
        p1(b, self->transparency);
        p1(b, self->outline);
        p4_1234(b, self->graphicShadow);
        p1(b, self->verticalFlip ? 1 : 0);
        p1(b, self->horizontalFlip ? 1 : 0);
    }
    if( self->type == 6 )
    {
        model_put(b, self->modelId);
        p2s_12(b, self->modelXOffset);
        p2s_12(b, self->modelYOffset);
        p2_12(b, self->modelXAngle);
        p2_12(b, self->modelYAngle);
        p2_12(b, self->modelZAngle);
        p2_12(b, self->modelZoom);
        p2_12(b, self->modelSeqId == -1 ? 65535 : self->modelSeqId);
        p1(b, self->modelOrthographic ? 1 : 0);
        p2_12(b, (uint16_t)self->aShort50);
        /* Both override shorts travel together whenever either size mode is
         * dynamic — see the decoder's note; gating them separately misaligns
         * everything after. */
        if( self->widthMode != 0 || self->heightMode != 0 )
        {
            p2_12(b, self->anInt5957);
            p2_12(b, self->anInt5920);
        }
    }
    if( self->type == 4 )
    {
        p2_12(b, self->textFont == -1 ? 65535 : self->textFont);
        component_write_jstring(b, self->text);
        p1(b, self->textLineHeight);
        p1(b, self->textHorizontalAlignment);
        p1(b, self->textVerticalAlignment);
        p1(b, self->textShadow ? 1 : 0);
        p4_1234(b, self->color);
    }
    if( self->type == 3 )
    {
        p4_1234(b, self->color);
        p1(b, self->fill ? 1 : 0);
        p1(b, self->transparency);
    }
    if( self->type == 9 )
    {
        p1(b, self->lineWidth);
        p4_1234(b, self->color);
        p1(b, self->lineDirection ? 1 : 0);
    }

    component_if3_osrs_tail_write(self, b);
}

static void
component_osrs_write(
    const struct RSCache_Dat2Component* self,
    void (*model_put)(struct RSCache_Buffer*, int32_t),
    struct RSCache_Buffer* b)
{
    /* IF1 and IF3 are one dispatch on the way in and one on the way out; the
     * caller should not have to know which era a component came from. */
    if( self->if3 )
        component_if3_write(self, model_put, b);
    else
        component_if1_write(self, model_put, b);
}

/* OldSchool encode, IF1 or IF3 by the component's own flag; `model_put`
 * writes type 6's model ids. The caller has checked the capacity
 * (RSCache_Dat2ComponentEncodeIf3Bound).
 *
 * D3: a field that does not fit its wire width (a baseWidth of 70000, a
 * modelXOffset of -40000) refuses the record -- returns 0 -- instead of
 * writing its low bits. The record is written once into a probe buffer
 * (src/rsbuffer.h, "Writers"), which records the misfit instead of asserting,
 * and only then into `out`. */
static uint32_t
component_osrs_put(
    const struct RSCache_Dat2Component* self,
    void (*model_put)(struct RSCache_Buffer*, int32_t),
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    component_osrs_write(self, model_put, &probe);
    bool unfit = RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    if( unfit )
        return 0;

    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, out, out_capacity);
    component_osrs_write(self, model_put, &buf);
    return buf.position;
}

static void
component_rs2_write(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b)
{
    if( self->if3 )
        component_if3_rs2_write(self, b);
    else
        component_if1_write(self, component_model_u16_put, b);
}

/* RS2 encode: what component_rs2_can_carry refuses, then the fits probe
 * (D3), as component_osrs_put. */
static uint32_t
component_rs2_put(
    const struct RSCache_Dat2Component* self,
    uint8_t* out,
    uint32_t out_capacity)
{
    if( !component_rs2_can_carry(self) )
        return 0;
    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    component_rs2_write(self, &probe);
    bool unfit = RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    if( unfit )
        return 0;

    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, out, out_capacity);
    component_rs2_write(self, &buf);
    return buf.position;
}
