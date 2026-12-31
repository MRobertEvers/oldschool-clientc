/*
 * component_osrs_launch_v1: the OldSchool launch build's interfaces (revision
 * 1, February 2013; the launch client's IfType.decode / decode3). See
 * component_forms.h.
 *
 * IF1 is component_osrs_v1's record unchanged (u16 type-6 model ids). IF3 is
 * the OldSchool record without:
 *
 *   - the four size / position mode bytes (every launch IF3 component is
 *     absolute; the modes decode as 0, so type 6's mode-gated override
 *     shorts are absent too);
 *   - type 0's no-click-through byte;
 *   - type 6's trailing short (aShort50);
 *   - type 9's line-direction byte;
 *
 * and type 5's flag byte is a plain tiling boolean (`g1 == 1`), no alpha bit.
 * A line's width is unsigned and only its height signed. From the click mask
 * on (name, ops, drag, target verb, 18 hooks, 3 transmit lists) it is the
 * OldSchool tail (component_if3_osrs_tail_get).
 *
 * The encoder refuses (returns 0) an IF3 record this shape cannot carry: a
 * nonzero size / position mode, alpha, no-click-through, a line direction,
 * a nonzero aShort50, and (D3) any field past its wire width.
 *
 * Measured: every interface of cache.osrs1 decodes to the byte under this
 * form and re-encodes identically (test/test_osrs1.c).
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "component_forms.h"

static void
component_osrs_launch_v1_decode_if1(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    component_if1_get(self, buf, component_model_u16_get);
}

static void
component_osrs_launch_v1_decode_if3(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf)
{
    self->if3 = true;
    g1(buf); // Skips the 255 marker

    self->type = g1(buf);
    self->clientCode = g2_12(buf);
    self->baseX = g2s_12(buf);
    self->baseY = g2s_12(buf);
    self->baseWidth = g2_12(buf);
    if( self->type == 9 )
        self->baseHeight = g2s_12(buf);
    else
        self->baseHeight = g2_12(buf);

    self->widthMode = 0;
    self->heightMode = 0;
    self->xMode = 0;
    self->yMode = 0;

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
    }
    if( self->type == 5 )
    {
        self->graphic = (int32_t)g4_1234(buf);
        self->angle = (int32_t)g2_12(buf);
        self->tiled = (g1(buf) == 1);
        self->alpha = false;
        self->transparency = g1(buf);
        self->outline = g1(buf);
        self->graphicShadow = (int32_t)g4_1234(buf);
        self->verticalFlip = (g1(buf) == 1);
        self->horizontalFlip = (g1(buf) == 1);
    }
    if( self->type == 6 )
    {
        self->modelType = 1;
        self->modelId = component_model_u16_get(buf);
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
    }

    component_if3_osrs_tail_get(self, buf);
}

static void
component_osrs_launch_v1_if3_write(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b)
{
    p1(b, 255); /* the IF3 marker the decoder skips */
    p1(b, self->type);
    p2_12(b, self->clientCode);
    p2s_12(b, self->baseX);
    p2s_12(b, self->baseY);
    p2_12(b, self->baseWidth);
    if( self->type == 9 )
        p2s_12(b, self->baseHeight);
    else
        p2_12(b, self->baseHeight);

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
    }
    if( self->type == 5 )
    {
        p4_1234(b, self->graphic);
        p2_12(b, self->angle);
        p1(b, self->tiled ? 1 : 0);
        p1(b, self->transparency);
        p1(b, self->outline);
        p4_1234(b, self->graphicShadow);
        p1(b, self->verticalFlip ? 1 : 0);
        p1(b, self->horizontalFlip ? 1 : 0);
    }
    if( self->type == 6 )
    {
        component_model_u16_put(b, self->modelId);
        p2s_12(b, self->modelXOffset);
        p2s_12(b, self->modelYOffset);
        p2_12(b, self->modelXAngle);
        p2_12(b, self->modelYAngle);
        p2_12(b, self->modelZAngle);
        p2_12(b, self->modelZoom);
        p2_12(b, self->modelSeqId == -1 ? 65535 : self->modelSeqId);
        p1(b, self->modelOrthographic ? 1 : 0);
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
    }

    component_if3_osrs_tail_write(self, b);
}

static void
component_osrs_launch_v1_write(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* b)
{
    if( self->if3 )
        component_osrs_launch_v1_if3_write(self, b);
    else
        component_if1_write(self, component_model_u16_put, b);
}

/* What the launch IF3 shape has no bytes for. */
static bool
component_osrs_launch_v1_can_carry(const struct RSCache_Dat2Component* self)
{
    if( !self->if3 )
        return true;
    return self->widthMode == 0 && self->heightMode == 0 && self->xMode == 0 &&
           self->yMode == 0 && !self->alpha && !self->noClickThrough &&
           !self->lineDirection && self->aShort50 == 0;
}

static uint32_t
component_osrs_launch_v1_encode(
    const struct RSCache_Dat2Component* self,
    uint8_t* out,
    uint32_t out_capacity)
{
    if( !component_osrs_launch_v1_can_carry(self) )
        return 0;

    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    component_osrs_launch_v1_write(self, &probe);
    bool unfit = RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    if( unfit )
        return 0;

    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, out, out_capacity);
    component_osrs_launch_v1_write(self, &buf);
    return buf.position;
}

const struct RSCache_ComponentForm component_osrs_launch_v1 = {
    .name = "component_osrs_launch_v1",
    .decode_if1 = component_osrs_launch_v1_decode_if1,
    .decode_if3 = component_osrs_launch_v1_decode_if3,
    .encode = component_osrs_launch_v1_encode,
};
