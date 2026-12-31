#include "mem/torirs_mem.h"
#include "audio/torirs_soundbank.h"
#include <assert.h>

#include "audio/torirs_audio.h"
#include "audio/torirs_font.h"

#include <rscache.h>

#include <stdlib.h>
#include <string.h>

void
ToriRS_SoundBank_Init(struct ToriRS_SoundBank* bank)
{
    assert(bank);
    memset(bank, 0, sizeof(*bank));
}

static void
free_sample_slot(
    struct ToriRS_SoundBank* bank,
    struct ToriRS_SoundBankSample* sample)
{
    bank->sample_bytes -= (long)sample->sound.sample_count * (long)sizeof(int16_t);
    ToriMem_Free(ToriMem_Assets(), sample->samples);
    memset(sample, 0, sizeof(*sample));
    sample->table = -1;
    sample->id = -1;
}

static void
free_patch_slot(struct ToriRS_SoundBankPatch* patch)
{
    RSCache_MusicPatchFree(patch->patch);
    ToriMem_Free(ToriMem_Audio(), patch->font);
    memset(patch, 0, sizeof(*patch));
    patch->patch_id = -1;
}

void
ToriRS_SoundBank_Free(struct ToriRS_SoundBank* bank)
{
    if( !bank )
        return;
    for( int i = 0; i < bank->patch_count; i++ )
        free_patch_slot(&bank->patches[i]);
    for( int i = 0; i < bank->sample_count; i++ )
        free_sample_slot(bank, &bank->samples[i]);
    ToriMem_Free(ToriMem_Audio(), bank->patches);
    ToriMem_Free(ToriMem_Audio(), bank->samples);
    memset(bank, 0, sizeof(*bank));
}

struct ToriRS_SoundBankPatch*
ToriRS_SoundBank_FindPatch(
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    if( patch_id < 0 )
        return NULL;
    assert(bank);
    for( int i = 0; i < bank->patch_count; i++ )
    {
        if( bank->patches[i].patch_id == patch_id )
            return &bank->patches[i];
    }
    return NULL;
}

struct ToriRS_SoundBankSample*
ToriRS_SoundBank_FindSample(
    struct ToriRS_SoundBank* bank,
    int table,
    int id)
{
    if( id < 0 )
        return NULL;
    assert(bank);
    for( int i = 0; i < bank->sample_count; i++ )
    {
        if( bank->samples[i].table == table && bank->samples[i].id == id )
            return &bank->samples[i];
    }
    return NULL;
}

/* The entry `patch_id`, made if need be, with no instrument in it. */
static struct ToriRS_SoundBankPatch*
empty_patch_slot(
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    struct ToriRS_SoundBankPatch* slot = ToriRS_SoundBank_FindPatch(bank, patch_id);

    if( slot )
    {
        RSCache_MusicPatchFree(slot->patch);
        ToriMem_Free(ToriMem_Audio(), slot->font);
    }
    else
    {
        if( bank->patch_count >= bank->patch_capacity )
        {
            int next = bank->patch_capacity > 0 ? bank->patch_capacity * 2 : 16;
            struct ToriRS_SoundBankPatch* grown =
                ToriMem_Realloc(ToriMem_Audio(), bank->patches, (size_t)next * sizeof(*grown));
            bank->patches = grown;
            bank->patch_capacity = next;
        }
        slot = &bank->patches[bank->patch_count++];
        memset(slot, 0, sizeof(*slot));
    }
    slot->patch_id = patch_id;
    slot->patch = NULL;
    slot->font = NULL;
    slot->resolved = false;
    for( int i = 0; i < 128; i++ )
        slot->note_sample[i] = -1;
    return slot;
}

struct ToriRS_SoundBankPatch*
ToriRS_SoundBank_AddPatch(
    struct ToriRS_SoundBank* bank,
    int patch_id,
    struct RSCache_MusicPatch* patch)
{
    struct ToriRS_SoundBankPatch* slot;

    if( patch_id < 0 )
    {
        RSCache_MusicPatchFree(patch);
        return NULL;
    }
    assert(bank);
    assert(patch);
    slot = empty_patch_slot(bank, patch_id);
    slot->patch = patch;
    return slot;
}

struct ToriRS_SoundBankPatch*
ToriRS_SoundBank_AddFontPreset(
    struct ToriRS_SoundBank* bank,
    int patch_id,
    struct ToriRS_FontPreset* font)
{
    struct ToriRS_SoundBankPatch* slot;

    assert(bank);
    assert(patch_id >= 0);
    assert(font);
    slot = empty_patch_slot(bank, patch_id);
    slot->font = font;
    return slot;
}

struct ToriRS_SoundBankSample*
ToriRS_SoundBank_AddSample(
    struct ToriRS_SoundBank* bank,
    int table,
    int id,
    int16_t* samples,
    int sample_count,
    int sample_rate,
    int loop_start,
    int loop_end,
    bool ping_pong)
{
    struct ToriRS_SoundBankSample* slot;

    /* The bank takes `samples` (an ASSET block) whatever happens next: kept,
     * or freed on every failure below. The caller drops its pointer either
     * way, and puts a decoder's buffer in ASSET first (ToriMem_TakeFromRSCache). */
    if( samples )
        assert(ToriMem_GroupOf(samples) == ToriMem_Assets());
    if( id < 0 || sample_count <= 0 )
    {
        ToriMem_Free(ToriMem_Assets(), samples);
        return NULL;
    }
    assert(bank);
    assert(samples);
    slot = ToriRS_SoundBank_FindSample(bank, table, id);
    if( slot )
    {
        free_sample_slot(bank, slot);
    }
    else
    {
        if( bank->sample_count >= bank->sample_capacity )
        {
            int next = bank->sample_capacity > 0 ? bank->sample_capacity * 2 : 64;
            struct ToriRS_SoundBankSample* grown =
                ToriMem_Realloc(ToriMem_Audio(), bank->samples, (size_t)next * sizeof(*grown));
            bank->samples = grown;
            bank->sample_capacity = next;
            /*
             * A grown array moves. Every patch holds *indices*, not pointers,
             * precisely so this realloc cannot dangle -- which is why
             * note_sample is an int and ToriRS_SoundBank_NoteSound does the
             * indirection.
             */
        }
        slot = &bank->samples[bank->sample_count++];
        memset(slot, 0, sizeof(*slot));
    }
    slot->table = table;
    slot->id = id;
    slot->samples = samples;
    slot->sound.samples = samples;
    slot->sound.sample_count = sample_count;
    slot->sound.sample_rate = sample_rate > 0 ? sample_rate : TORIRS_AUDIO_SAMPLE_RATE;
    slot->sound.loop_start = loop_start;
    slot->sound.loop_end = loop_end;
    slot->sound.ping_pong = ping_pong;
    bank->sample_bytes += (long)sample_count * (long)sizeof(int16_t);
    return slot;
}

/** Index of a sample slot, or -1. */
static int
sample_index(
    struct ToriRS_SoundBank* bank,
    int table,
    int id)
{
    for( int i = 0; i < bank->sample_count; i++ )
    {
        if( bank->samples[i].table == table && bank->samples[i].id == id )
            return i;
    }
    return -1;
}

static int
resolve_font(
    struct ToriRS_SoundBank* bank,
    struct ToriRS_FontPreset* font)
{
    int missing = 0;

    for( int i = 0; i < font->region_count; i++ )
    {
        struct ToriRS_FontRegion* const region = &font->regions[i];

        if( region->sample >= 0 )
            continue;
        region->sample = sample_index(bank, TORIRS_SOUNDBANK_TABLE_FONT, region->sample_id);
        if( region->sample >= 0 )
            bank->samples[region->sample].ref_count++;
        else
            missing++;
    }
    return missing;
}

int
ToriRS_SoundBank_ResolvePatch(
    struct ToriRS_SoundBank* bank,
    struct ToriRS_SoundBankPatch* patch)
{
    int missing = 0;

    assert(patch);
    if( patch->font )
    {
        assert(bank);
        missing = resolve_font(bank, patch->font);
        patch->resolved = missing == 0;
        return missing;
    }
    if( !patch->patch )
        return 0;
    assert(bank);
    for( int note = 0; note < 128; note++ )
    {
        int id = RSCache_MusicPatchNoteSampleId(patch->patch, note);
        int table;
        int index;

        if( id < 0 )
            continue;
        if( patch->note_sample[note] >= 0 )
            continue;
        table = RSCache_MusicPatchNoteIsMusicSample(patch->patch, note)
                    ? TORIRS_SOUNDBANK_TABLE_MUSIC
                    : TORIRS_SOUNDBANK_TABLE_EFFECTS;
        index = sample_index(bank, table, id);
        if( index < 0 )
        {
            missing++;
            continue;
        }
        patch->note_sample[note] = index;
        bank->samples[index].ref_count++;
    }
    patch->resolved = missing == 0;
    return missing;
}

const struct ToriRS_PcmSound*
ToriRS_SoundBank_NoteSound(
    struct ToriRS_SoundBank* bank,
    const struct ToriRS_SoundBankPatch* patch,
    int note)
{
    int index;

    if( note < 0 || note >= 128 )
        return NULL;
    assert(bank);
    assert(patch);
    index = patch->note_sample[note];
    if( index < 0 || index >= bank->sample_count )
        return NULL;
    if( !bank->samples[index].samples )
        return NULL;
    return &bank->samples[index].sound;
}

void
ToriRS_SoundBank_RetainPatch(
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    struct ToriRS_SoundBankPatch* patch = ToriRS_SoundBank_FindPatch(bank, patch_id);
    if( patch )
        patch->ref_count++;
}

/** Drop the last slot into `index`, keeping the arrays dense. */
static void
compact_patch(
    struct ToriRS_SoundBank* bank,
    int index)
{
    bank->patch_count--;
    if( index != bank->patch_count )
        bank->patches[index] = bank->patches[bank->patch_count];
}

/**
 * Remove a sample slot and fix up every patch index that pointed past it.
 *
 * Compaction moves the last slot into the hole, so exactly two indices change:
 * the removed one becomes invalid and the last one becomes `index`.
 */
static void
compact_sample(
    struct ToriRS_SoundBank* bank,
    int index)
{
    int moved_from;

    free_sample_slot(bank, &bank->samples[index]);
    bank->sample_count--;
    moved_from = bank->sample_count;
    if( index != moved_from )
        bank->samples[index] = bank->samples[moved_from];

    for( int p = 0; p < bank->patch_count; p++ )
    {
        for( int note = 0; note < 128; note++ )
        {
            int at = bank->patches[p].note_sample[note];
            if( at == index )
                bank->patches[p].note_sample[note] = -1;
            else if( at == moved_from )
                bank->patches[p].note_sample[note] = index;
        }
        for( int r = 0; bank->patches[p].font && r < bank->patches[p].font->region_count; r++ )
        {
            int* const at = &bank->patches[p].font->regions[r].sample;
            if( *at == index )
                *at = -1;
            else if( *at == moved_from )
                *at = index;
        }
    }
}

void
ToriRS_SoundBank_ReleasePatch(
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    struct ToriRS_SoundBankPatch* patch = ToriRS_SoundBank_FindPatch(bank, patch_id);
    int patch_index;

    if( !bank || !patch )
        return;
    if( --patch->ref_count > 0 )
        return;

    for( int note = 0; note < 128; note++ )
    {
        int index = patch->note_sample[note];
        if( index < 0 || index >= bank->sample_count )
            continue;
        patch->note_sample[note] = -1;
        if( --bank->samples[index].ref_count <= 0 )
            compact_sample(bank, index);
    }
    for( int r = 0; patch->font && r < patch->font->region_count; r++ )
    {
        int const index = patch->font->regions[r].sample;
        if( index < 0 )
            continue;
        patch->font->regions[r].sample = -1;
        if( --bank->samples[index].ref_count <= 0 )
            compact_sample(bank, index);
    }

    patch_index = (int)(patch - bank->patches);
    free_patch_slot(patch);
    compact_patch(bank, patch_index);
}
