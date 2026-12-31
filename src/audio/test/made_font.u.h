#ifndef AUDIO_TEST_MADE_FONT_U_H
#define AUDIO_TEST_MADE_FONT_U_H

/*
 * A small SoundFont and small songs, made in memory for the tests of General MIDI
 * (font_music_test.c, engine/dat1/test/dat1_music_load_test.c). make_font() makes g_font;
 * make_midi() makes g_midi.
 */

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum
{
    RATE = 22050
};

/* ---- bytes ---- */

struct Bytes
{
    uint8_t data[400000];
    int size;
};

static void
put(
    struct Bytes* b,
    void const* from,
    int count)
{
    assert(b->size + count <= (int)sizeof(b->data));
    memcpy(b->data + b->size, from, (size_t)count);
    b->size += count;
}

static void
low_first(
    struct Bytes* b,
    uint32_t value,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        uint8_t const byte = i < 4 ? (uint8_t)(value >> (8 * i)) : 0;
        put(b, &byte, 1);
    }
}

static void
high_first(
    struct Bytes* b,
    uint32_t value,
    int count)
{
    for( int i = count - 1; i >= 0; i-- )
    {
        uint8_t const byte = (uint8_t)(value >> (8 * i));
        put(b, &byte, 1);
    }
}

/* ---- a SoundFont ---- */

/* A second of a sine that is 441 Hz at its own rate: 50 samples a wave. */
enum
{
    WAVE = 50,
    SAMPLES = 22050,
    LOOP_FROM = 1000,
    LOOP_WAVES = 100
};

struct Value
{
    int what;
    int is;
};
#define KEYS(low, high) { 43, (low) | (high) << 8 }
#define VELOCITIES(low, high) { 44, (low) | (high) << 8 }

struct FontParts
{
    struct Bytes presets, preset_zones, preset_values, instruments, instrument_zones,
        instrument_values, samples;
    int preset_zone_count, preset_value_count, instrument_count, instrument_zone_count,
        instrument_value_count;
};
static struct FontParts g_parts;
static struct Bytes g_font;

static void
name(
    struct Bytes* b,
    char const* text)
{
    char field[20] = { 0 };

    snprintf(field, sizeof(field), "%s", text);
    put(b, field, 20);
}

static void
begin_instrument(
    int bank,
    int program)
{
    struct FontParts* const p = &g_parts;

    name(&p->presets, "test");
    low_first(&p->presets, (uint32_t)program, 2);
    low_first(&p->presets, (uint32_t)bank, 2);
    low_first(&p->presets, (uint32_t)p->preset_zone_count++, 2);
    low_first(&p->presets, 0, 12);
    low_first(&p->preset_zones, (uint32_t)p->preset_value_count++, 2);
    low_first(&p->preset_zones, 0, 2);
    low_first(&p->preset_values, 41, 2);
    low_first(&p->preset_values, (uint32_t)p->instrument_count++, 2);
    name(&p->instruments, "test");
    low_first(&p->instruments, (uint32_t)p->instrument_zone_count, 2);
}

/* The values, up to one of 53: the sample. */
static void
region(struct Value const* values)
{
    struct FontParts* const p = &g_parts;

    low_first(&p->instrument_zones, (uint32_t)p->instrument_value_count, 2);
    low_first(&p->instrument_zones, 0, 2);
    p->instrument_zone_count++;
    for( int i = 0;; i++ )
    {
        low_first(&p->instrument_values, (uint32_t)values[i].what, 2);
        low_first(&p->instrument_values, (uint32_t)values[i].is & 0xFFFF, 2);
        p->instrument_value_count++;
        if( values[i].what == 53 )
            return;
    }
}

static void
sample_head(
    int start,
    int count,
    int rate,
    int correction)
{
    struct Bytes* const b = &g_parts.samples;
    int const correction_byte = correction & 255;

    name(b, "sine");
    low_first(b, (uint32_t)start, 4);
    low_first(b, (uint32_t)(start + count), 4);
    low_first(b, (uint32_t)(start + LOOP_FROM), 4);
    low_first(b, (uint32_t)(start + LOOP_FROM + LOOP_WAVES * WAVE), 4);
    low_first(b, (uint32_t)rate, 4);
    low_first(b, 69, 1); /* 440 Hz is this key's */
    low_first(b, (uint32_t)correction_byte, 1);
    low_first(b, 0, 2);
    low_first(b, 1, 2);
}

static int
chunk_begin(
    struct Bytes* b,
    char const* id,
    char const* list)
{
    put(b, id, 4);
    low_first(b, 0, 4);
    if( list )
        put(b, list, 4);
    return b->size - (list ? 4 : 0);
}

static void
chunk_end(
    struct Bytes* b,
    int from)
{
    uint32_t const size = (uint32_t)(b->size - from);

    for( int i = 0; i < 4; i++ )
        b->data[from - 4 + i] = (uint8_t)(size >> (8 * i));
    if( size & 1 )
        low_first(b, 0, 1);
}

static void
chunk(
    struct Bytes* b,
    char const* id,
    struct Bytes const* body)
{
    int const from = chunk_begin(b, id, NULL);

    put(b, body->data, body->size);
    chunk_end(b, from);
}

#define LOUD { 38, -12000 } /* an end without a release */

static void
make_font(void)
{
    struct FontParts* const p = &g_parts;
    struct Bytes* const f = &g_font;
    int riff;
    int list;
    int smpl;

    /* 0: a sine that loops, and dies at once when its key is up. */
    begin_instrument(0, 0);
    region((struct Value[]){
        KEYS(0, 90), LOUD, { 54, 1 },
           { 53, 0 }
    });
    /* 1: it is half as loud (6.02 dB), to the right, and 50 cents up by its values. */
    begin_instrument(0, 1);
    region((struct Value[]){
        LOUD, { 48, 60  },
         { 17, 500 },
         { 52, 50  },
         { 54, 1   },
         { 53, 0   }
    });
    /* 2: soft and hard are two samples (an octave apart), and hard has two layers. */
    begin_instrument(0, 2);
    region((struct Value[]){
        VELOCITIES(1, 63), { 54, 1 },
          { 53, 0 }
    });
    region((struct Value[]){
        VELOCITIES(64, 127), { 17, -500 },
          { 54, 1    },
          { 53, 1    }
    });
    region((struct Value[]){
        VELOCITIES(64, 127), { 17, 500 },
          { 54, 1   },
          { 53, 1   }
    });
    /* 3: an attack of half a second, then a decay to 12 dB down; a release of a second. */
    begin_instrument(0, 3);
    region((struct Value[]){
        { 34, -1200 },
        { 36, 0     },
        { 37, 120   },
        { 38, 0     },
        { 54, 1     },
        { 53, 0     }
    });
    /* 4: its sample is played once. */
    begin_instrument(0, 4);
    region((struct Value[]){
        { 53, 0 }
    });
    /* 5: a vibrato of a semitone, 5 Hz, at once. */
    begin_instrument(0, 5);
    region((struct Value[]){
        { 6,  100  },
        { 24, -851 },
        { 54, 1    },
        { 53, 0    }
    });
    /* 0 of bank 8: a variation. */
    begin_instrument(8, 0);
    region((struct Value[]){
        LOUD, { 51, 12 },
         { 54, 1  },
         { 53, 0  }
    });
    /* The drums: 42 ends 46, which rings. */
    begin_instrument(128, 0);
    region((struct Value[]){
        KEYS(42, 42), { 57, 1 },
          LOUD, { 54, 1 },
          { 53, 1 }
    });
    region((struct Value[]){
        KEYS(46, 46), { 57, 1    },
          { 38, 4000 },
          { 54, 1    },
          { 53, 0    }
    });

    /* The last of each list. */
    name(&p->presets, "EOP");
    low_first(&p->presets, 0, 4);
    low_first(&p->presets, (uint32_t)p->preset_zone_count, 2);
    low_first(&p->presets, 0, 12);
    low_first(&p->preset_zones, (uint32_t)p->preset_value_count, 2);
    low_first(&p->preset_zones, 0, 2);
    name(&p->instruments, "EOI");
    low_first(&p->instruments, (uint32_t)p->instrument_zone_count, 2);
    low_first(&p->instrument_zones, (uint32_t)p->instrument_value_count, 2);
    low_first(&p->instrument_zones, 0, 2);
    /* 441 Hz: 4 cents above key 69, which the second takes back. */
    sample_head(0, SAMPLES, RATE, 0);
    sample_head(SAMPLES, SAMPLES, RATE * 2, 0);
    sample_head(0, 0, 0, 0);

    riff = chunk_begin(f, "RIFF", "sfbk");
    list = chunk_begin(f, "LIST", "INFO");
    chunk_end(f, list);
    list = chunk_begin(f, "LIST", "sdta");
    smpl = chunk_begin(f, "smpl", NULL);
    for( int s = 0; s < 2; s++ )
        for( int i = 0; i < SAMPLES; i++ )
            low_first(f, (uint32_t)(int32_t)lrint(16000.0 * sin(6.283185307179586 * i / WAVE)), 2);
    chunk_end(f, smpl);
    chunk_end(f, list);
    list = chunk_begin(f, "LIST", "pdta");
    chunk(f, "phdr", &p->presets);
    chunk(f, "pbag", &p->preset_zones);
    chunk(f, "pgen", &p->preset_values);
    chunk(f, "inst", &p->instruments);
    chunk(f, "ibag", &p->instrument_zones);
    chunk(f, "igen", &p->instrument_values);
    chunk(f, "shdr", &p->samples);
    chunk_end(f, list);
    chunk_end(f, riff);
}

/* ---- a song: events at ticks of a millisecond ---- */

struct Event
{
    int ms;
    int status;
    int first;
    int second; /* -1: it has none */
};

static struct Bytes g_midi;

#define ON(ms, channel, key, velocity) { ms, 0x90 | (channel), key, velocity }
#define OFF(ms, channel, key) { ms, 0x80 | (channel), key, 0 }
#define PROGRAM(ms, channel, program) { ms, 0xC0 | (channel), program, -1 }
#define CONTROL(ms, channel, what, value) { ms, 0xB0 | (channel), what, value }

static void
make_midi(
    struct Event const* events,
    int count,
    int end_ms)
{
    int length_at;
    int now = 0;

    g_midi.size = 0;
    put(&g_midi, "MThd", 4);
    high_first(&g_midi, 6, 4);
    high_first(&g_midi, 1, 2);
    high_first(&g_midi, 1, 2);
    high_first(&g_midi, 500, 2); /* ticks for half a second */
    put(&g_midi, "MTrk", 4);
    length_at = g_midi.size;
    high_first(&g_midi, 0, 4);
    for( int i = 0; i <= count; i++ )
    {
        int const at = i < count ? events[i].ms : end_ms;
        int const wait = at - now;

        assert(wait >= 0);
        if( wait >= 128 )
            high_first(&g_midi, (uint32_t)(wait >> 7 | 128), 1);
        high_first(&g_midi, (uint32_t)(wait & 127), 1);
        now = at;
        if( i == count )
        {
            put(&g_midi, "\xFF\x2F\x00", 3);
            break;
        }
        high_first(&g_midi, (uint32_t)events[i].status, 1);
        high_first(&g_midi, (uint32_t)events[i].first, 1);
        if( events[i].second >= 0 )
            high_first(&g_midi, (uint32_t)events[i].second, 1);
    }
    for( int i = 0; i < 4; i++ )
        g_midi.data[length_at + i] =
            (uint8_t)((uint32_t)(g_midi.size - length_at - 4) >> (24 - 8 * i));
}

#endif
