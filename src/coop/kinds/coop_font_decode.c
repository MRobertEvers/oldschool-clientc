#include "coop/kinds/coop_font_decode.h"

#include "coop/coop_flat.h"
#include "coop/kinds/coop_archive_bytes.h"
#include "engine/torirs_font_from_rscache.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"

#include <assert.h>

struct CoopParcel*
CoopFontDecode_In(
    struct RSCache const* profile,
    int font_id)
{
    struct CoopFontDecodeIn head = { 0 };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* const in = CoopParcel_New(&layout);

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(font_id >= 0);
    head.profile = CoopProfile_Of(profile);
    head.font_id = font_id;
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static void
put_font(
    struct CoopFlat* flat,
    void* to,
    void const* from)
{
    struct ToriRS_Font* const font = to;
    struct ToriRS_Font const* const made = from;

    for( int i = 0; i < TORIRS_FONT_GLYPH_COUNT; i++ )
        CoopFlat_Put(flat, &font->glyph_alpha[i], made->glyph_alpha[i],
            (size_t)made->glyph_width[i] * (size_t)made->glyph_height[i]);
}

struct ToriRS_Font*
CoopFontDecode_Open(struct CoopParcel const* part)
{
    void* memory;

    assert(part);
    memory = ToriMem_Alloc(ToriMem_Assets(), CoopFlat_Bytes(part));
    assert(memory);
    return CoopFlat_Open(part, memory);
}

enum ToriRS_TaskStep
CoopFontDecode_Begin(struct CoopSealed* self)
{
    struct CoopFontDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopFontDecodeIn);

    CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_FONTS, in->font_id));
    CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->font_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopFontDecode_Step(struct CoopSealed* self)
{
    struct CoopFontDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopFontDecodeIn);
    uint64_t const metrics = CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_FONTS, in->font_id);
    uint64_t const glyphs = CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->font_id);
    struct RSCache_Dat2DiskArchive metrics_archive;
    struct RSCache_Dat2DiskArchive glyphs_archive;
    struct RSCache profile;
    struct ToriRS_Font* font;

    if( self->answers[0].status != COOP_OK || self->answers[1].status != COOP_OK )
        return CoopSealed_Fail(self);
    metrics_archive = CoopArchiveBytes_Archive(self->answers[0].parcel, metrics);
    glyphs_archive = CoopArchiveBytes_Archive(self->answers[1].parcel, glyphs);
    profile = CoopProfile_Bind(&in->profile);
    font = ToriRS_FontFromDat2Archives(&profile, &metrics_archive, &glyphs_archive, in->font_id);
    if( !font )
        return CoopSealed_Fail(self);
    font->one_block = true;
    self->emit = CoopFlat_New(put_font, font, sizeof(*font));
    font->one_block = false;
    ToriRS_FontFree(font);
    return TORIRS_STEP_DONE;
}
