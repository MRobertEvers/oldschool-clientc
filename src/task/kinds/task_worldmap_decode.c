#include "task/kinds/task_worldmap_decode.h"

#include "task/kinds/task_archive_bytes.h"
#include "mem/torirs_mem.h"

#include <assert.h>

enum
{
    COMPOSITE,
    TEXTURE,
    ARCHIVES,
};

struct CoopParcel*
CoopWorldMapDecode_In(
    struct RSCache const* profile,
    int composite_archive,
    int texture_archive)
{
    struct CoopLayout layout = { 0 };
    struct CoopWorldMapDecodeIn head = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = CoopProfile_Of(profile);
    head.composite_archive = composite_archive;
    head.texture_archive = texture_archive;
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* On to the next archive, asked for when it comes to it. */
static enum ToriRS_TaskStep
next_archive(struct CoopWorldMapDecodeState* state)
{
    RSCache_FileListFree(state->files);
    state->files = NULL;
    state->asked = 0;
    return ++state->archive < ARCHIVES ? TORIRS_STEP_MORE : TORIRS_STEP_DONE;
}

static enum ToriRS_TaskStep
next_file(struct CoopWorldMapDecodeState* state)
{
    return ++state->file < state->files->file_count ? TORIRS_STEP_MORE : next_archive(state);
}

static int
archive_id(
    struct CoopSealed const* self,
    struct CoopWorldMapDecodeState const* state)
{
    struct CoopWorldMapDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopWorldMapDecodeIn);

    return state->archive == COMPOSITE ? in->composite_archive : in->texture_archive;
}

static struct RSCache_Dat2DiskArchive
archive_in_hand(
    struct CoopSealed const* self,
    struct CoopWorldMapDecodeState const* state)
{
    return CoopArchiveBytes_Archive(
        self->answers[0].parcel, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP, archive_id(self, state)));
}

/* An archive that is absent, lists no files or does not split has none: its
 * half of the map is empty, and the other half still shows. */
static enum ToriRS_TaskStep
open_archive(
    struct CoopSealed* self,
    struct CoopWorldMapDecodeState* state)
{
    int const id = archive_id(self, state);
    struct RSCache_Dat2DiskArchive archive;

    if( id < 0 )
        return next_archive(state);
    if( !state->asked )
    {
        state->asked = 1;
        CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_WORLDMAP, id));
        return TORIRS_STEP_WAIT;
    }
    if( self->answers[0].status != COOP_OK )
        return next_archive(state);
    archive = archive_in_hand(self, state);
    if( archive.data_size > 0 && archive.file_count > 0 && archive.file_ids )
        state->files = RSCache_FileListNewFromDecode(archive.data, archive.data_size, archive.file_count);
    state->file = 0;
    return state->files && state->files->file_count > 0 ? TORIRS_STEP_MORE : next_archive(state);
}

/* What every part says of the file in hand. */
static struct CoopWorldMapDecodeOut
head_of(
    struct CoopSealed const* self,
    struct CoopWorldMapDecodeState const* state)
{
    return (struct CoopWorldMapDecodeOut){
        .area_id = archive_in_hand(self, state).file_ids[state->file],
        .overview = state->archive == TEXTURE,
        .file_count = state->files->file_count,
        .file = state->file,
    };
}

static enum ToriRS_TaskStep
decode_composite(
    struct CoopSealed* self,
    struct CoopWorldMapDecodeState* state)
{
    struct RSCache_FileList const* const files = state->files;
    struct CoopWorldMapDecodeOut head = head_of(self, state);
    struct RSCache_WorldMapArea area = { .id = head.area_id };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));

    RSCache_WorldMapAreaDecodeIconsInplaceProfile(
        &state->profile, &area, files->files[state->file], files->file_sizes[state->file]);
    head.region_count = area.region_count;
    head.icon_count = area.icon_count;
    head.regions = CoopLayout_Add(&layout, (size_t)area.region_count * sizeof(*area.regions));
    head.icons = CoopLayout_Add(&layout, (size_t)area.icon_count * sizeof(*area.icons));
    self->emit = CoopParcel_New(&layout);
    CoopParcel_Write(self->emit, at, &head, sizeof(head));
    CoopParcel_Write(self->emit, head.regions, area.regions, (size_t)area.region_count * sizeof(*area.regions));
    CoopParcel_Write(self->emit, head.icons, area.icons, (size_t)area.icon_count * sizeof(*area.icons));
    RSCache_WorldMapAreaFreeInplace(&area);
    return next_file(state);
}

static enum ToriRS_TaskStep
decode_overview(
    struct CoopSealed* self,
    struct CoopWorldMapDecodeState* state)
{
    struct RSCache_FileList const* const files = state->files;
    enum PngDecodeStep step = PNG_DECODE_STEP_FAILED;
    struct CoopWorldMapDecodeOut head = head_of(self, state);
    struct CoopLayout layout = { 0 };
    uint32_t* pixels = NULL;
    CoopOffset at;

    if( state->decoding || PngDecode_StepsBegin(&state->png, ToriMem_Assets(), files->files[state->file],
                               files->file_sizes[state->file], PNG_DECODE_ALPHA_OPAQUE) )
    {
        state->decoding = 1;
        step = PngDecode_StepsRun(&state->png, COOP_WORLDMAP_PNG_STEP_BYTES);
        if( step == PNG_DECODE_STEP_MORE )
            return TORIRS_STEP_MORE;
    }
    at = CoopLayout_Add(&layout, sizeof(head));
    if( step == PNG_DECODE_STEP_DONE )
    {
        int width;
        int height;

        PngDecode_StepsTake(&state->png, &width, &height, &pixels);
        head.width = width;
        head.height = height;
        head.pixels = CoopLayout_Add(&layout, (size_t)width * (size_t)height * sizeof(*pixels));
    }
    PngDecode_StepsEnd(&state->png);
    state->decoding = 0;
    self->emit = CoopParcel_New(&layout);
    CoopParcel_Write(self->emit, at, &head, sizeof(head));
    if( pixels )
        CoopParcel_Write(
            self->emit, head.pixels, pixels, (size_t)head.width * (size_t)head.height * sizeof(*pixels));
    ToriMem_Free(ToriMem_Assets(), pixels);
    return next_file(state);
}

enum ToriRS_TaskStep
CoopWorldMapDecode_Begin(struct CoopSealed* self)
{
    struct CoopWorldMapDecodeState* const state = self->state;

    state->profile = CoopProfile_Bind(&COOP_PARCEL_READ_ROOT(self->in, struct CoopWorldMapDecodeIn)->profile);
    return open_archive(self, state);
}

enum ToriRS_TaskStep
CoopWorldMapDecode_Step(struct CoopSealed* self)
{
    struct CoopWorldMapDecodeState* const state = self->state;

    if( !state->files )
        return open_archive(self, state);
    return state->archive == COMPOSITE ? decode_composite(self, state) : decode_overview(self, state);
}

void
CoopWorldMapDecode_Free(void* state)
{
    struct CoopWorldMapDecodeState* const self = state;

    PngDecode_StepsEnd(&self->png);
    RSCache_FileListFree(self->files);
}
