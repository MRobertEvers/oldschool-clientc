#include "audio/torirs_sf2.h"

#include "audio/torirs_font.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

/* Bytes of a record of each list. */
enum
{
    PRESET_BYTES = 38,
    ZONE_BYTES = 4,
    VALUE_BYTES = 4,
    INSTRUMENT_BYTES = 22,
    SAMPLE_HEAD_BYTES = 46
};

/* What a value is of: the format's "generators". */
enum Sf2Value
{
    SF2_START = 0,
    SF2_END = 1,
    SF2_LOOP_START = 2,
    SF2_LOOP_END = 3,
    SF2_START_COARSE = 4,
    SF2_TREMOLO_TO_PITCH = 5,
    SF2_VIBRATO_TO_PITCH = 6,
    SF2_ENVELOPE_TO_PITCH = 7,
    SF2_FILTER_FREQUENCY = 8,
    SF2_END_COARSE = 12,
    SF2_TREMOLO_TO_VOLUME = 13,
    SF2_PAN = 17,
    SF2_TREMOLO_DELAY = 21,
    SF2_TREMOLO_FREQUENCY = 22,
    SF2_VIBRATO_DELAY = 23,
    SF2_VIBRATO_FREQUENCY = 24,
    SF2_PITCH_DELAY = 25,
    SF2_VOLUME_DELAY = 33,
    /* After a delay: attack, hold, decay, sustain, release, hold by key, decay by key. */
    SF2_INSTRUMENT = 41,
    SF2_KEYS = 43,
    SF2_VELOCITIES = 44,
    SF2_LOOP_START_COARSE = 45,
    SF2_ATTENUATION = 48,
    SF2_LOOP_END_COARSE = 50,
    SF2_COARSE_TUNE = 51,
    SF2_FINE_TUNE = 52,
    SF2_SAMPLE = 53,
    SF2_LOOPS = 54,
    SF2_CENTS_PER_KEY = 56,
    SF2_GROUP = 57,
    SF2_ROOT_KEY = 58,
    SF2_VALUES = 59
};

/* The filter's frequency when nothing asks for one: 20 kHz. */
#define SF2_FILTER_OPEN 13500
/* A time that is none, and one so near to it that it is meant to be. */
#define SF2_NO_TIME (-12000)
#define SF2_NEARLY_NO_TIME (-11950)

static int
read_u16(uint8_t const* at)
{
    return at[0] | at[1] << 8;
}

static int
read_s16(uint8_t const* at)
{
    return (int16_t)read_u16(at);
}

static uint32_t
read_u32(uint8_t const* at)
{
    return (uint32_t)read_u16(at) | (uint32_t)read_u16(at + 2) << 16;
}

/* ---- the file ---- */

static struct
{
    char const* name;
    size_t list; /* in struct ToriRS_Sf2 */
    int record_bytes;
} const k_lists[] = {
    { "phdr", offsetof(struct ToriRS_Sf2, presets),           PRESET_BYTES      },
    { "pbag", offsetof(struct ToriRS_Sf2, preset_zones),      ZONE_BYTES        },
    { "pgen", offsetof(struct ToriRS_Sf2, preset_values),     VALUE_BYTES       },
    { "inst", offsetof(struct ToriRS_Sf2, instruments),       INSTRUMENT_BYTES  },
    { "ibag", offsetof(struct ToriRS_Sf2, instrument_zones),  ZONE_BYTES        },
    { "igen", offsetof(struct ToriRS_Sf2, instrument_values), VALUE_BYTES       },
    { "shdr", offsetof(struct ToriRS_Sf2, sample_heads),      SAMPLE_HEAD_BYTES },
};
#define LISTS (sizeof(k_lists) / sizeof(k_lists[0]))

static void
read_list(
    struct ToriRS_Sf2* font,
    uint8_t const* name,
    uint8_t const* body,
    uint32_t size)
{
    for( size_t i = 0; i < LISTS; i++ )
        if( memcmp(name, k_lists[i].name, 4) == 0 )
        {
            struct ToriRS_Sf2List* const list =
                (struct ToriRS_Sf2List*)((char*)font + k_lists[i].list);

            list->data = body;
            list->count = (int)(size / (uint32_t)k_lists[i].record_bytes);
        }
}

/* The chunks of [at, end); a list has chunks in it. */
static bool
read_chunks(
    struct ToriRS_Sf2* font,
    uint8_t const* at,
    uint8_t const* end)
{
    while( end - at >= 8 )
    {
        uint8_t const* const body = at + 8;
        uint32_t const size = read_u32(at + 4);

        if( size > (size_t)(end - body) )
            return false;
        if( memcmp(at, "LIST", 4) == 0 )
        {
            if( size < 4 || !read_chunks(font, body + 4, body + size) )
                return false;
        }
        else if( memcmp(at, "smpl", 4) == 0 )
        {
            font->samples = body;
            font->sample_count = (int)(size / 2u);
        }
        else
            read_list(font, at, body, size);
        /* Chunks begin at even places. */
        if( size + (size & 1u) > (size_t)(end - body) )
            break;
        at = body + size + (size & 1u);
    }
    return true;
}

/* Of each list the last record only says where the one before it ends. The places that a list
 * names in the next one, `from` bytes into its records, rise and are in it. */
static bool
places_are_good(
    struct ToriRS_Sf2List const* list,
    int record_bytes,
    int from,
    struct ToriRS_Sf2List const* next)
{
    int before = 0;

    if( list->count < 1 )
        return false;
    for( int i = 0; i < list->count; i++ )
    {
        int const place = read_u16(list->data + i * record_bytes + from);

        if( place < before || place > next->count )
            return false;
        before = place;
    }
    return true;
}

static bool
lists_are_good(struct ToriRS_Sf2 const* font)
{
    return font->sample_heads.count > 0 &&
           places_are_good(&font->presets, PRESET_BYTES, 24, &font->preset_zones) &&
           places_are_good(&font->preset_zones, ZONE_BYTES, 0, &font->preset_values) &&
           places_are_good(&font->instruments, INSTRUMENT_BYTES, 20, &font->instrument_zones) &&
           places_are_good(&font->instrument_zones, ZONE_BYTES, 0, &font->instrument_values);
}

bool
ToriRS_Sf2_Open(
    struct ToriRS_Sf2* font,
    uint8_t const* bytes,
    int size)
{
    assert(font);
    assert(bytes);
    memset(font, 0, sizeof(*font));
    if( size < 12 || memcmp(bytes, "RIFF", 4) != 0 || memcmp(bytes + 8, "sfbk", 4) != 0 )
        return false;
    return read_chunks(font, bytes + 12, bytes + size) && font->samples && lists_are_good(font);
}

/* ---- its tables alone: this name, how many samples the font has, and the lists as chunks ---- */

static char const k_tables_name[8] = "sf2tabl1";

static struct ToriRS_Sf2List const*
list_at(
    struct ToriRS_Sf2 const* font,
    size_t i)
{
    return (struct ToriRS_Sf2List const*)((char const*)font + k_lists[i].list);
}

int
ToriRS_Sf2_TablesSize(struct ToriRS_Sf2 const* font)
{
    int size = (int)sizeof(k_tables_name) + 4;

    assert(font);
    for( size_t i = 0; i < LISTS; i++ )
        size += 8 + list_at(font, i)->count * k_lists[i].record_bytes;
    return size;
}

static uint8_t*
write_u32(
    uint8_t* to,
    uint32_t value)
{
    for( int i = 0; i < 4; i++ )
        to[i] = (uint8_t)(value >> (8 * i));
    return to + 4;
}

void
ToriRS_Sf2_WriteTables(
    struct ToriRS_Sf2 const* font,
    uint8_t* to)
{
    assert(font);
    assert(to);
    memcpy(to, k_tables_name, sizeof(k_tables_name));
    to = write_u32(to + sizeof(k_tables_name), (uint32_t)font->sample_count);
    for( size_t i = 0; i < LISTS; i++ )
    {
        /* A record is of an even size, so each chunk begins at an even place. */
        size_t const size = (size_t)list_at(font, i)->count * (size_t)k_lists[i].record_bytes;

        memcpy(to, k_lists[i].name, 4);
        to = write_u32(to + 4, (uint32_t)size);
        memcpy(to, list_at(font, i)->data, size);
        to += size;
    }
}

bool
ToriRS_Sf2_OpenTables(
    struct ToriRS_Sf2* font,
    uint8_t const* bytes,
    int size)
{
    int const head = (int)sizeof(k_tables_name) + 4;

    assert(font);
    assert(bytes);
    memset(font, 0, sizeof(*font));
    if( size < head || memcmp(bytes, k_tables_name, sizeof(k_tables_name)) != 0 ||
        !read_chunks(font, bytes + head, bytes + size) )
        return false;
    font->samples = NULL;
    font->sample_count = (int)(read_u32(bytes + sizeof(k_tables_name)) & 0x7FFFFFFFu);
    return lists_are_good(font);
}

int
ToriRS_Sf2_FindPreset(
    struct ToriRS_Sf2 const* font,
    int bank,
    int program)
{
    assert(font);
    for( int i = 0; i + 1 < font->presets.count; i++ )
    {
        uint8_t const* const record = font->presets.data + i * PRESET_BYTES;

        if( read_u16(record + 20) == program && read_u16(record + 22) == bank )
            return i;
    }
    return -1;
}

bool
ToriRS_Sf2_HasFilters(struct ToriRS_Sf2 const* font)
{
    assert(font);
    for( int i = 0; i < font->instrument_values.count; i++ )
    {
        uint8_t const* const record = font->instrument_values.data + i * VALUE_BYTES;

        if( read_u16(record) == SF2_FILTER_FREQUENCY && read_s16(record + 2) < SF2_FILTER_OPEN )
            return true;
    }
    return false;
}

/* ---- a region ---- */

/* What a zone says; one of a preset is added to one of an instrument. */
struct Sf2Zone
{
    int value[SF2_VALUES];
    int key_low;
    int key_high;
    int velocity_low;
    int velocity_high;
};

static void
zone_init(
    struct Sf2Zone* zone,
    bool of_preset)
{
    memset(zone, 0, sizeof(*zone));
    zone->key_high = 127;
    zone->velocity_high = 127;
    zone->value[SF2_ROOT_KEY] = -1;
    if( of_preset )
        return;
    zone->value[SF2_CENTS_PER_KEY] = 100;
    zone->value[SF2_TREMOLO_DELAY] = SF2_NO_TIME;
    zone->value[SF2_VIBRATO_DELAY] = SF2_NO_TIME;
    for( int i = 0; i < 6; i++ )
        if( i != 4 ) /* the sustain is a level */
        {
            zone->value[SF2_PITCH_DELAY + i] = SF2_NO_TIME;
            zone->value[SF2_VOLUME_DELAY + i] = SF2_NO_TIME;
        }
}

/* Values [first, end) of `values` over what `zone` has. The number of the last thing it
 * points to (`points_to`: an instrument or a sample), or -1: then it is for all zones. */
static int
zone_read(
    struct Sf2Zone* zone,
    struct ToriRS_Sf2List const* values,
    int first,
    int end,
    int points_to)
{
    int thing = -1;

    for( int i = first; i < end; i++ )
    {
        uint8_t const* const record = values->data + i * VALUE_BYTES;
        int const what = read_u16(record);

        if( what == SF2_KEYS )
        {
            zone->key_low = record[2];
            zone->key_high = record[3];
        }
        else if( what == SF2_VELOCITIES )
        {
            zone->velocity_low = record[2];
            zone->velocity_high = record[3];
        }
        else if( what == points_to )
            thing = read_u16(record + 2);
        else if( what < SF2_VALUES )
            zone->value[what] = read_s16(record + 2);
    }
    return thing;
}

static int
limited(
    int value,
    int low,
    int high)
{
    return value < low ? low : value > high ? high : value;
}

/* The sum of the two, of what may be in a preset too. */
static int
sum_of(
    struct Sf2Zone const* zone,
    struct Sf2Zone const* preset,
    enum Sf2Value what,
    int low,
    int high)
{
    return limited(zone->value[what] + preset->value[what], low, high);
}

static float
seconds_of(int cents)
{
    return cents < SF2_NEARLY_NO_TIME ? 0.0f : powf(2.0f, (float)cents / 1200.0f);
}

static float
hertz_of(int cents)
{
    return 8.176f * powf(2.0f, (float)cents / 1200.0f);
}

static struct ToriRS_FontEnvelope
envelope_of(
    struct Sf2Zone const* zone,
    struct Sf2Zone const* preset,
    enum Sf2Value delay)
{
    struct ToriRS_FontEnvelope e;
    bool const is_volume = delay == SF2_VOLUME_DELAY;
    int const hold = sum_of(zone, preset, (enum Sf2Value)(delay + 2), SF2_NO_TIME, 5000);
    int const decay = sum_of(zone, preset, (enum Sf2Value)(delay + 3), SF2_NO_TIME, 8000);
    int const sustain =
        sum_of(zone, preset, (enum Sf2Value)(delay + 4), 0, is_volume ? 1440 : 1000);

    e.delay = seconds_of(sum_of(zone, preset, delay, SF2_NO_TIME, 5000));
    e.attack = seconds_of(sum_of(zone, preset, (enum Sf2Value)(delay + 1), SF2_NO_TIME, 8000));
    e.release = seconds_of(sum_of(zone, preset, (enum Sf2Value)(delay + 5), SF2_NO_TIME, 8000));
    e.hold_by_key = (float)sum_of(zone, preset, (enum Sf2Value)(delay + 6), -1200, 1200);
    e.decay_by_key = (float)sum_of(zone, preset, (enum Sf2Value)(delay + 7), -1200, 1200);
    e.hold = e.hold_by_key != 0.0f ? (float)hold : seconds_of(hold);
    e.decay = e.decay_by_key != 0.0f ? (float)decay : seconds_of(decay);
    /* Tenths of a decibel down; thousandths of the whole. */
    e.sustain = !is_volume       ? 1.0f - (float)sustain / 1000.0f
                : sustain < 1000 ? powf(10.0f, (float)sustain * -0.005f)
                                 : 0.0f;
    return e;
}

/* False: its sample is not one, or no longer in the file. */
static bool
region_of(
    struct ToriRS_Sf2 const* font,
    struct Sf2Zone const* zone,
    struct Sf2Zone const* preset,
    int sample_id,
    struct ToriRS_FontRegion* region)
{
    uint8_t const* const head = font->sample_heads.data + sample_id * SAMPLE_HEAD_BYTES;
    uint32_t const start = read_u32(head + 20);
    uint32_t const end = read_u32(head + 24);
    int const loops = zone->value[SF2_LOOPS] & 3;
    int length;

    /* The last head is none; one of a ROM has no samples here. */
    if( sample_id + 1 >= font->sample_heads.count || start >= end ||
        end > (uint32_t)font->sample_count || read_u32(head + 36) == 0 ||
        (read_u16(head + 44) & 0x8000) != 0 )
        return false;
    length = (int)(end - start);
    memset(region, 0, sizeof(*region));
    region->key_low = (uint8_t)(zone->key_low > preset->key_low ? zone->key_low : preset->key_low);
    region->key_high =
        (uint8_t)(zone->key_high < preset->key_high ? zone->key_high : preset->key_high);
    region->velocity_low =
        (uint8_t)(zone->velocity_low > preset->velocity_low ? zone->velocity_low
                                                            : preset->velocity_low);
    region->velocity_high =
        (uint8_t)(zone->velocity_high < preset->velocity_high ? zone->velocity_high
                                                              : preset->velocity_high);
    region->sample_id = sample_id;
    region->sample = -1;
    region->start =
        limited(zone->value[SF2_START] + zone->value[SF2_START_COARSE] * 32768, 0, length - 1);
    region->end = limited(
        length + zone->value[SF2_END] + zone->value[SF2_END_COARSE] * 32768,
        region->start + 1,
        length);
    region->loop_start = (int)(read_u32(head + 28) - start) + zone->value[SF2_LOOP_START] +
                         zone->value[SF2_LOOP_START_COARSE] * 32768;
    /* The file names the first one after the loop. */
    region->loop_end = (int)(read_u32(head + 32) - start) - 1 + zone->value[SF2_LOOP_END] +
                       zone->value[SF2_LOOP_END_COARSE] * 32768;
    if( region->loop_end >= region->end )
        region->loop_end = region->end - 1;
    region->loop = loops == 1   ? TORIRS_FONT_LOOP_ALWAYS
                   : loops == 3 ? TORIRS_FONT_LOOP_HELD
                                : TORIRS_FONT_LOOP_NONE;
    if( region->loop_start < 0 || region->loop_start >= region->loop_end )
        region->loop = TORIRS_FONT_LOOP_NONE;

    region->root_key = zone->value[SF2_ROOT_KEY] >= 0 ? zone->value[SF2_ROOT_KEY] : head[40];
    region->tune = (zone->value[SF2_COARSE_TUNE] + preset->value[SF2_COARSE_TUNE]) * 100 +
                   zone->value[SF2_FINE_TUNE] + preset->value[SF2_FINE_TUNE] + (int8_t)head[41];
    region->cents_per_key = zone->value[SF2_CENTS_PER_KEY] + preset->value[SF2_CENTS_PER_KEY];
    region->attenuation = (float)sum_of(zone, preset, SF2_ATTENUATION, 0, 1440) * 0.1f;
    region->pan = (float)sum_of(zone, preset, SF2_PAN, -500, 500) * 0.001f;
    region->group = zone->value[SF2_GROUP];

    region->volume = envelope_of(zone, preset, SF2_VOLUME_DELAY);
    region->pitch = envelope_of(zone, preset, SF2_PITCH_DELAY);
    region->pitch_envelope_cents = sum_of(zone, preset, SF2_ENVELOPE_TO_PITCH, -12000, 12000);
    region->tremolo_delay = seconds_of(sum_of(zone, preset, SF2_TREMOLO_DELAY, SF2_NO_TIME, 5000));
    region->tremolo_hertz = hertz_of(sum_of(zone, preset, SF2_TREMOLO_FREQUENCY, -16000, 4500));
    region->tremolo_cents = sum_of(zone, preset, SF2_TREMOLO_TO_PITCH, -12000, 12000);
    region->tremolo_decibels = (float)sum_of(zone, preset, SF2_TREMOLO_TO_VOLUME, -960, 960) * 0.1f;
    region->vibrato_delay = seconds_of(sum_of(zone, preset, SF2_VIBRATO_DELAY, SF2_NO_TIME, 5000));
    region->vibrato_hertz = hertz_of(sum_of(zone, preset, SF2_VIBRATO_FREQUENCY, -16000, 4500));
    region->vibrato_cents = sum_of(zone, preset, SF2_VIBRATO_TO_PITCH, -12000, 12000);
    return true;
}

static bool
region_is_played(
    struct ToriRS_FontRegion const* region,
    uint8_t const notes[16])
{
    if( region->velocity_low > region->velocity_high )
        return false;
    for( int key = region->key_low; key <= region->key_high && key < 128; key++ )
        if( notes[key >> 3] >> (key & 7) & 1 )
            return true;
    return false;
}

/* ---- a preset ---- */

int
ToriRS_Sf2_SampleOf(
    struct ToriRS_Sf2 const* font,
    int sample_id,
    int* count)
{
    uint8_t const* const head = font->sample_heads.data + sample_id * SAMPLE_HEAD_BYTES;
    int const start = (int)read_u32(head + 20);

    assert(sample_id >= 0);
    assert(sample_id + 1 < font->sample_heads.count);
    assert(count);
    *count = (int)read_u32(head + 24) - start;
    return start;
}

void
ToriRS_Sf2_AddSample(
    struct ToriRS_Sf2 const* font,
    int sample_id,
    uint8_t const* bytes,
    struct ToriRS_SoundBank* bank)
{
    int const rate = (int)read_u32(font->sample_heads.data + sample_id * SAMPLE_HEAD_BYTES + 36);
    int16_t* samples;
    int count;

    assert(bytes);
    assert(bank);
    (void)ToriRS_Sf2_SampleOf(font, sample_id, &count);
    samples = ToriMem_Alloc(ToriMem_Assets(), (size_t)count * sizeof(*samples));
    assert(samples);
    for( int i = 0; i < count; i++ )
        samples[i] = (int16_t)read_u16(bytes + i * 2);
    ToriRS_SoundBank_AddSample(
        bank, TORIRS_SOUNDBANK_TABLE_FONT, sample_id, samples, count, rate, 0, 0, false);
}

void
ToriRS_Sf2_AddSamples(
    struct ToriRS_Sf2 const* font,
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    struct ToriRS_FontPreset const* const made = ToriRS_SoundBank_FindPatch(bank, patch_id)->font;

    assert(font);
    assert(font->samples);
    assert(made);
    for( int i = 0; i < made->region_count; i++ )
    {
        int const id = made->regions[i].sample_id;
        int count;

        if( !ToriRS_SoundBank_FindSample(bank, TORIRS_SOUNDBANK_TABLE_FONT, id) )
            ToriRS_Sf2_AddSample(
                font, id, font->samples + (size_t)ToriRS_Sf2_SampleOf(font, id, &count) * 2u, bank);
    }
}

/* The regions of instrument `instrument` under `preset`, that `notes` reach, after the
 * `count` in `regions`, which grows. */
static struct ToriRS_FontPreset*
add_regions(
    struct ToriRS_Sf2 const* font,
    int instrument,
    struct Sf2Zone const* preset,
    uint8_t const notes[16],
    struct ToriRS_FontPreset* made)
{
    uint8_t const* const record = font->instruments.data + instrument * INSTRUMENT_BYTES;
    int const first = read_u16(record + 20);
    int const end = read_u16(record + INSTRUMENT_BYTES + 20);
    struct Sf2Zone for_all;

    zone_init(&for_all, false);
    for( int z = first; z < end && z + 1 < font->instrument_zones.count; z++ )
    {
        uint8_t const* const bag = font->instrument_zones.data + z * ZONE_BYTES;
        struct Sf2Zone zone = for_all;
        struct ToriRS_FontRegion region;
        int const sample_id = zone_read(
            &zone, &font->instrument_values, read_u16(bag), read_u16(bag + ZONE_BYTES), SF2_SAMPLE);

        if( sample_id < 0 )
        {
            if( z == first )
                for_all = zone;
            continue;
        }
        if( sample_id >= font->sample_heads.count ||
            !region_of(font, &zone, preset, sample_id, &region) ||
            !region_is_played(&region, notes) )
            continue;
        made = ToriMem_Realloc(
            ToriMem_Audio(),
            made,
            sizeof(*made) + (size_t)(made->region_count + 1) * sizeof(made->regions[0]));
        assert(made);
        made->regions[made->region_count++] = region;
    }
    return made;
}

void
ToriRS_Sf2_AddPreset(
    struct ToriRS_Sf2 const* font,
    int preset,
    uint8_t const notes[16],
    struct ToriRS_SoundBank* bank,
    int patch_id)
{
    struct ToriRS_FontPreset* made;
    struct Sf2Zone for_all;
    int first;
    int end;

    assert(font);
    assert(preset >= 0);
    assert(preset + 1 < font->presets.count);
    assert(notes);
    assert(bank);
    made = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*made));
    assert(made);
    first = read_u16(font->presets.data + preset * PRESET_BYTES + 24);
    end = read_u16(font->presets.data + (preset + 1) * PRESET_BYTES + 24);
    zone_init(&for_all, true);
    for( int z = first; z < end && z + 1 < font->preset_zones.count; z++ )
    {
        uint8_t const* const bag = font->preset_zones.data + z * ZONE_BYTES;
        struct Sf2Zone zone = for_all;
        int const instrument = zone_read(
            &zone, &font->preset_values, read_u16(bag), read_u16(bag + ZONE_BYTES), SF2_INSTRUMENT);

        if( instrument >= 0 && instrument + 1 < font->instruments.count )
            made = add_regions(font, instrument, &zone, notes, made);
        else if( instrument < 0 && z == first )
            for_all = zone;
    }
    ToriRS_SoundBank_AddFontPreset(bank, patch_id, made);
}
