#include "task/kinds/task_font_decode.h"

#include "task/task_flat.h"
#include "task/kinds/task_archive_bytes.h"
#include "engine/torirs_font_from_rscache.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"

#include <assert.h>

struct TaskParcel*
TaskFontDecode_In(
    struct RSCache const* profile,
    int font_id)
{
    struct TaskFontDecodeIn head = { 0 };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const in = TaskParcel_New(&layout);

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(font_id >= 0);
    head.profile = TaskCacheProfile_Of(profile);
    head.font_id = font_id;
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

static void
put_font(
    struct TaskFlat* flat,
    void* to,
    void const* from)
{
    struct ToriRS_Font* const font = to;
    struct ToriRS_Font const* const made = from;

    for( int i = 0; i < TORIRS_FONT_GLYPH_COUNT; i++ )
        TaskFlat_Put(flat, &font->glyph_alpha[i], made->glyph_alpha[i],
            (size_t)made->glyph_width[i] * (size_t)made->glyph_height[i]);
}

struct ToriRS_Font*
TaskFontDecode_Open(struct TaskParcel const* part)
{
    void* memory;

    assert(part);
    memory = ToriMem_Alloc(ToriMem_Assets(), TaskFlat_Bytes(part));
    assert(memory);
    return TaskFlat_Open(part, memory);
}

enum ToriRS_TaskStep
TaskFontDecode_Begin(struct TaskSealed* self)
{
    struct TaskFontDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskFontDecodeIn);

    TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_FONTS, in->font_id));
    TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->font_id));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskFontDecode_Step(struct TaskSealed* self)
{
    struct TaskFontDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskFontDecodeIn);
    uint64_t const metrics = TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_FONTS, in->font_id);
    uint64_t const glyphs = TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, in->font_id);
    struct RSCache_Dat2DiskArchive metrics_archive;
    struct RSCache_Dat2DiskArchive glyphs_archive;
    struct RSCache profile;
    struct ToriRS_Font* font;

    if( self->answers[0].status != TASK_OK || self->answers[1].status != TASK_OK )
        return TaskSealed_Fail(self);
    metrics_archive = TaskArchiveBytes_Archive(self->answers[0].parcel, metrics);
    glyphs_archive = TaskArchiveBytes_Archive(self->answers[1].parcel, glyphs);
    profile = TaskCacheProfile_Bind(&in->profile);
    font = ToriRS_FontFromDat2Archives(&profile, &metrics_archive, &glyphs_archive, in->font_id);
    if( !font )
        return TaskSealed_Fail(self);
    font->one_block = true;
    self->emit = TaskFlat_New(put_font, font, sizeof(*font));
    font->one_block = false;
    ToriRS_FontFree(font);
    return TORIRS_STEP_DONE;
}
