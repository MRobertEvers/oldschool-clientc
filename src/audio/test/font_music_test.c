/*
 * General MIDI on a SoundFont (audio/torirs_sf2, torirs_font_voice, torirs_midi_song, and
 * what the bank, the synth and the player have for it). The SoundFont and the songs are
 * made here: no file of a cache or a server is read.
 *
 *   make -C src test-font-music
 */

#include "audio/test/made_font.u.h"
#include "audio/torirs_font.h"
#include "audio/torirs_midi_song.h"
#include "audio/torirs_midi_synth.h"
#include "audio/torirs_music.h"
#include "audio/torirs_sf2.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <math.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- playing it ---- */

struct Play
{
    struct ToriRS_Sf2 font;
    struct ToriRS_SoundBank bank;
    struct ToriRS_MidiSynth synth;
    struct RSCache_MusicSong* song;
    int16_t* pcm;
    int frames;
};

static void
play(
    struct Play* p,
    struct Event const* events,
    int count,
    int end_ms,
    int frames,
    bool looping)
{
    memset(p, 0, sizeof(*p));
    make_midi(events, count, end_ms);
    assert(ToriRS_Sf2_Open(&p->font, g_font.data, g_font.size));
    ToriRS_SoundBank_Init(&p->bank);
    p->song = ToriRS_MidiSong_New(g_midi.data, g_midi.size);
    assert(p->song);
    for( int i = 0; i < p->song->patch_count; i++ )
    {
        int const id = p->song->patches[i].patch_id;
        int const preset = ToriRS_MidiSong_PresetOf(&p->font, id);

        assert(preset >= 0);
        ToriRS_Sf2_AddPreset(&p->font, preset, p->song->patches[i].notes, &p->bank, id);
        ToriRS_Sf2_AddSamples(&p->font, &p->bank, id);
        assert(
            ToriRS_SoundBank_ResolvePatch(&p->bank, ToriRS_SoundBank_FindPatch(&p->bank, id)) == 0);
        ToriRS_SoundBank_RetainPatch(&p->bank, id);
    }
    ToriRS_MidiSynth_Init(&p->synth, &p->bank, RATE);
    p->synth.general_midi = true;
    assert(ToriRS_MidiSynth_Play(&p->synth, p->song->midi, p->song->midi_size, looping));
    p->frames = frames;
    p->pcm = calloc((size_t)frames * 2u, sizeof(*p->pcm));
    assert(p->pcm);
    /* Blocks that fit nothing: where they end may not be heard. */
    for( int at = 0; at < frames; at += 333 )
        ToriRS_MidiSynth_Render(&p->synth, p->pcm + at * 2, frames - at < 333 ? frames - at : 333);
}

static void
play_end(struct Play* p)
{
    ToriRS_MidiSynth_Free(&p->synth);
    for( int i = 0; i < p->song->patch_count; i++ )
        ToriRS_SoundBank_ReleasePatch(&p->bank, p->song->patches[i].patch_id);
    CHECK(p->bank.patch_count == 0, "a patch is left");
    CHECK(p->bank.sample_count == 0, "a sample is left");
    CHECK(p->bank.sample_bytes == 0, "%ld bytes are left", p->bank.sample_bytes);
    ToriRS_SoundBank_Free(&p->bank);
    RSCache_MusicSongFree(p->song);
    free(p->pcm);
}

static double
loudness(
    struct Play const* p,
    int side,
    int from_ms,
    int ms)
{
    int const from = from_ms * RATE / 1000;
    int const count = ms * RATE / 1000;
    double sum = 0.0;

    assert(from + count <= p->frames);
    for( int i = from; i < from + count; i++ )
        sum += (double)p->pcm[i * 2 + side] * (double)p->pcm[i * 2 + side];
    return sqrt(sum / count);
}

static double
decibels(
    double a,
    double b)
{
    return 20.0 * log10(a / b);
}

/* Of the whole waves in it: from where the first begins to where the last does. */
static double
hertz(
    struct Play const* p,
    int side,
    int from_ms,
    int ms)
{
    int const from = from_ms * RATE / 1000;
    int const count = ms * RATE / 1000;
    double first = -1.0;
    double last = -1.0;
    int waves = -1;

    for( int i = from; i < from + count - 1; i++ )
    {
        int const a = p->pcm[i * 2 + side];
        int const b = p->pcm[i * 2 + 2 + side];

        if( a >= 0 || b < 0 )
            continue;
        last = (double)i + (double)-a / (double)(b - a);
        if( first < 0.0 )
            first = last;
        waves++;
    }
    return waves > 0 ? waves * (double)RATE / (last - first) : 0.0;
}

#define NEAR(is, meant, by) (fabs((is) - (meant)) <= (by))
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---- the file ---- */

static void
test_reader(void)
{
    struct ToriRS_Sf2 font;
    uint8_t* const copy = malloc((size_t)g_font.size);

    assert(copy);
    printf("-- the reader\n");
    CHECK(ToriRS_Sf2_Open(&font, g_font.data, g_font.size), "it does not open");
    CHECK(font.sample_count == SAMPLES * 2, "%d samples", font.sample_count);
    CHECK(ToriRS_Sf2_FindPreset(&font, 0, 3) == 3, "program 3");
    CHECK(ToriRS_Sf2_FindPreset(&font, 128, 0) == 7, "the drums");
    CHECK(ToriRS_Sf2_FindPreset(&font, 0, 77) == -1, "one that is not there");
    CHECK(!ToriRS_Sf2_HasFilters(&font), "it has no filter");
    /* The last record of a list is none. */
    CHECK(ToriRS_Sf2_FindPreset(&font, 0, 0) == 0, "program 0");

    /* The synth's numbers: a variation there is not is the plain one, drums are the standard. */
    CHECK(ToriRS_MidiSong_PresetOf(&font, 8 << 14) == 6, "the variation");
    CHECK(ToriRS_MidiSong_PresetOf(&font, 9 << 14) == 0, "a variation there is not");
    CHECK(ToriRS_MidiSong_PresetOf(&font, 128) == 7, "standard drums");
    CHECK(ToriRS_MidiSong_PresetOf(&font, 128 + 25) == 7, "drums there are not");
    CHECK(ToriRS_MidiSong_PresetOf(&font, 77) == -1, "an instrument there is not");

    /* Its tables alone say the same, and where the samples are. */
    {
        int const size = ToriRS_Sf2_TablesSize(&font);
        uint8_t* const tables = malloc((size_t)size);
        struct ToriRS_Sf2 cut;
        int count = 0;

        assert(tables);
        ToriRS_Sf2_WriteTables(&font, tables);
        CHECK(ToriRS_Sf2_OpenTables(&cut, tables, size), "the tables do not open");
        CHECK(
            cut.samples == NULL && cut.sample_count == SAMPLES * 2, "%d samples", cut.sample_count);
        CHECK(ToriRS_Sf2_FindPreset(&cut, 128, 0) == 7, "the drums, of the tables");
        CHECK(
            ToriRS_Sf2_SampleOf(&cut, 1, &count) == SAMPLES && count == SAMPLES,
            "the second sample");
        CHECK(!ToriRS_Sf2_Open(&cut, tables, size), "they are no whole font");
        for( int short_by = 1; short_by < size; short_by += 7 )
            CHECK(
                !ToriRS_Sf2_OpenTables(&cut, tables, size - short_by) || short_by < 46,
                "%d less open",
                short_by);
        free(tables);
    }

    /* Cut short anywhere, or with any of its numbers wild, it is refused or read, and never past
     * its end (the sanitizer's to see). */
    for( int size = 0; size < g_font.size; size += size < 200 ? 1 : 997 )
        CHECK(!ToriRS_Sf2_Open(&font, g_font.data, size), "%d bytes of it open", size);
    for( int at = 88300; at < g_font.size; at++ )
    {
        struct ToriRS_SoundBank bank;
        uint8_t all[16];

        memcpy(copy, g_font.data, (size_t)g_font.size);
        copy[at] = 0xF3;
        memset(all, 255, sizeof(all));
        if( !ToriRS_Sf2_Open(&font, copy, g_font.size) )
            continue;
        ToriRS_SoundBank_Init(&bank);
        for( int i = 0; i + 1 < font.presets.count; i++ )
        {
            ToriRS_Sf2_AddPreset(&font, i, all, &bank, i);
            ToriRS_Sf2_AddSamples(&font, &bank, i);
        }
        ToriRS_SoundBank_Free(&bank);
    }
    free(copy);
}

/* ---- the song ---- */

static void
test_song(void)
{
    struct Event const events[] = { PROGRAM(0, 0, 5),     ON(0, 0, 60, 90),  OFF(10, 0, 60),
                                    CONTROL(20, 0, 0, 8), PROGRAM(20, 0, 0), ON(20, 0, 61, 90),
                                    OFF(30, 0, 61),       ON(40, 9, 36, 90), ON(50, 1, 100, 0) };
    struct RSCache_MusicSong* song;
    struct Bytes* const riff = calloc(1, sizeof(*riff));

    assert(riff);
    printf("-- what a song plays\n");
    make_midi(events, COUNT(events), 100);
    song = ToriRS_MidiSong_New(g_midi.data, g_midi.size);
    CHECK(song != NULL, "it is none");
    CHECK(song->patch_count == 3, "%d instruments", song->patch_count);
    CHECK(
        song->patches[0].patch_id == 5 && RSCache_MusicSongPatchUsesNote(&song->patches[0], 60),
        "the first");
    CHECK(
        song->patches[1].patch_id == 8 << 14 &&
            RSCache_MusicSongPatchUsesNote(&song->patches[1], 61),
        "the second");
    CHECK(
        song->patches[2].patch_id == 128 && RSCache_MusicSongPatchUsesNote(&song->patches[2], 36),
        "the drums");
    RSCache_MusicSongFree(song);

    put(riff, "RIFF", 4);
    low_first(riff, (uint32_t)(g_midi.size + 12), 4);
    put(riff, "RMIDdata", 8);
    low_first(riff, (uint32_t)g_midi.size, 4);
    put(riff, g_midi.data, g_midi.size);
    song = ToriRS_MidiSong_New(riff->data, riff->size);
    CHECK(song != NULL && song->midi_size == g_midi.size, "one in a RIFF file");
    RSCache_MusicSongFree(song);
    CHECK(ToriRS_MidiSong_New(g_font.data, g_font.size) == NULL, "a font is a song");
    free(riff);
}

/* ---- how a note sounds ---- */

static void
test_note(void)
{
    struct Event const events[] = { ON(0, 0, 69, 127),    OFF(1000, 0, 69), PROGRAM(1100, 0, 1),
                                    ON(1100, 0, 69, 127), OFF(1600, 0, 69), PROGRAM(1700, 0, 0),
                                    ON(1700, 0, 57, 127), OFF(2200, 0, 57) };
    struct Play p;
    double one;

    printf("-- pitch, level and side\n");
    play(&p, events, COUNT(events), 2300, RATE * 24 / 10, false);
    one = loudness(&p, 0, 100, 800);
    /* 16000 at its top, and half of the power on each side. */
    CHECK(NEAR(decibels(one, 16000.0 / sqrt(2.0) * sqrt(0.5)), 0.0, 0.05), "level %.1f", one);
    CHECK(NEAR(one, loudness(&p, 1, 100, 800), 1.0), "it is not in the middle");
    /* 0.9 s is longer than its loop, and as long as the sample itself: past the seams. */
    CHECK(NEAR(hertz(&p, 0, 50, 900), 441.0, 0.02), "%.3f Hz", hertz(&p, 0, 50, 900));
    CHECK(loudness(&p, 0, 1015, 60) == 0.0, "it rings on");

    CHECK(loudness(&p, 0, 1200, 300) == 0.0, "the right one is on the left");
    CHECK(
        NEAR(decibels(loudness(&p, 1, 1200, 300), one), -6.0 + 3.0103, 0.05),
        "6 dB down, all on one side: %.2f",
        decibels(loudness(&p, 1, 1200, 300), one));
    CHECK(
        NEAR(hertz(&p, 1, 1150, 400), 441.0 * pow(2.0, 50.0 / 1200.0), 0.05),
        "50 cents up: %.3f Hz",
        hertz(&p, 1, 1150, 400));
    CHECK(
        NEAR(hertz(&p, 0, 1750, 400), 220.5, 0.02),
        "an octave down: %.3f Hz",
        hertz(&p, 0, 1750, 400));
    CHECK(
        p.synth.stats.notes_dropped_no_patch + p.synth.stats.notes_dropped_no_sample == 0,
        "notes were dropped");
    CHECK(ToriRS_MidiSynth_Finished(&p.synth), "it is not over");
    play_end(&p);
}

static void
test_channel(void)
{
    struct Event const events[] = {
        CONTROL(0, 0, 7, 127),   ON(0, 0, 69, 127),      CONTROL(400, 0, 7, 64),
        CONTROL(800, 0, 7, 127), CONTROL(800, 0, 10, 0), { 1200, 0xE0, 0, 0  },
        OFF(1600, 0, 69),        { 1650, 0xE0, 0, 64 },
                CONTROL(1650, 0, 10, 64),
        ON(1700, 0, 69, 64),     OFF(2100, 0, 69),       CONTROL(2200, 0, 64, 127),
        ON(2200, 0, 69, 127),    OFF(2300, 0, 69),       CONTROL(2700, 0, 64, 0)
    };
    struct Play p;
    double one;

    printf("-- a channel's volume, pan, bend and pedal\n");
    play(&p, events, COUNT(events), 2900, RATE * 3, false);
    one = loudness(&p, 0, 100, 250);
    /* The fine half of the volume stays as it was, all the way up. */
    CHECK(
        NEAR(
            decibels(loudness(&p, 0, 450, 250), one),
            60.0 * log10((64.0 * 128.0 + 127.0) / 16383.0),
            0.1),
        "volume 64: %.2f dB",
        decibels(loudness(&p, 0, 450, 250), one));
    CHECK(
        NEAR(decibels(loudness(&p, 0, 850, 250), one), 3.01, 0.05),
        "all left: %.2f dB",
        decibels(loudness(&p, 0, 850, 250), one));
    CHECK(
        loudness(&p, 1, 850, 250) < 2.0,
        "all left, and still right: %.2f",
        loudness(&p, 1, 850, 250));
    CHECK(
        NEAR(hertz(&p, 0, 1250, 300), 441.0 * pow(2.0, -2.0 / 12.0), 0.1),
        "two semitones down: %.2f Hz",
        hertz(&p, 0, 1250, 300));
    CHECK(
        NEAR(decibels(loudness(&p, 0, 1800, 250), one), 20.0 * log10(64.0 / 127.0), 0.1),
        "velocity 64: %.2f dB",
        decibels(loudness(&p, 0, 1800, 250), one));
    CHECK(NEAR(decibels(loudness(&p, 0, 2400, 250), one), 0.0, 0.1), "the pedal does not hold it");
    CHECK(loudness(&p, 0, 2720, 100) == 0.0, "the pedal does not let it go");
    play_end(&p);
}

static void
test_layers(void)
{
    struct Event const events[] = {
        PROGRAM(0, 0, 2), ON(0, 0, 69, 60), OFF(400, 0, 69), ON(500, 0, 69, 127), OFF(900, 0, 69)
    };
    struct Play p;

    printf("-- layers\n");
    play(&p, events, COUNT(events), 1000, RATE * 11 / 10, false);
    CHECK(p.bank.sample_count == 2, "%d samples", p.bank.sample_count);
    CHECK(NEAR(hertz(&p, 0, 50, 300), 441.0, 0.05), "soft: %.2f Hz", hertz(&p, 0, 50, 300));
    CHECK(NEAR(hertz(&p, 0, 550, 300), 882.0, 0.05), "hard: %.2f Hz", hertz(&p, 0, 550, 300));
    CHECK(
        NEAR(decibels(loudness(&p, 0, 550, 300), 16000.0 / sqrt(2.0)), 0.0, 0.05),
        "hard, its left layer");
    CHECK(
        NEAR(decibels(loudness(&p, 1, 550, 300), 16000.0 / sqrt(2.0)), 0.0, 0.05),
        "hard, its right layer");
    CHECK(p.synth.stats.notes_started == 2, "%d notes", p.synth.stats.notes_started);
    play_end(&p);
}

static void
test_envelope(void)
{
    struct Event const events[] = { PROGRAM(0, 0, 3), ON(0, 0, 69, 127), OFF(2000, 0, 69) };
    struct Play p;
    double const full = 16000.0 / 2.0;

    printf("-- the envelope of the volume\n");
    play(&p, events, COUNT(events), 2050, RATE * 3, false);
    /* Up in a straight line; then 80 dB a second down, to 12; then the same again. */
    CHECK(
        NEAR(loudness(&p, 0, 245, 10) / full, 0.5, 0.01),
        "half way up: %.3f",
        loudness(&p, 0, 245, 10) / full);
    CHECK(
        NEAR(decibels(loudness(&p, 0, 1000, 900), full), -12.0, 0.1),
        "it is held at %.2f dB",
        decibels(loudness(&p, 0, 1000, 900), full));
    CHECK(
        NEAR(decibels(loudness(&p, 0, 2245, 10), full), -12.0 - 0.25 * 80.14, 0.5),
        "a quarter second after: %.2f dB",
        decibels(loudness(&p, 0, 2245, 10), full));
    CHECK(!ToriRS_MidiSynth_Playing(&p.synth), "the song is over");
    play_end(&p);
}

static void
test_oscillator(void)
{
    struct Event const events[] = { PROGRAM(0, 0, 5), ON(0, 0, 69, 127), OFF(1000, 0, 69) };
    struct Play p;
    double low = 1e9;
    double high = 0.0;

    printf("-- the vibrato\n");
    play(&p, events, COUNT(events), 1010, RATE * 11 / 10, false);
    for( int ms = 20; ms < 960; ms += 5 )
    {
        double const f = hertz(&p, 0, ms, 12);

        low = f < low ? f : low;
        high = f > high ? f : high;
    }
    CHECK(
        NEAR(1200.0 * log2(high / 441.0), 94.0, 7.0),
        "up by %.1f cents",
        1200.0 * log2(high / 441.0));
    CHECK(
        NEAR(1200.0 * log2(low / 441.0), -94.0, 7.0),
        "down by %.1f cents",
        1200.0 * log2(low / 441.0));
    /* As much above as below. */
    CHECK(NEAR(1200.0 * log2(hertz(&p, 0, 100, 800) / 441.0), 0.0, 4.0), "in the middle");
    play_end(&p);
}

static void
test_group(void)
{
    struct Event const events[] = {
        ON(0, 9, 46, 127), OFF(100, 9, 46), ON(500, 9, 42, 127), OFF(510, 9, 42)
    };
    struct Play p;

    printf("-- one of a group ends the other\n");
    play(&p, events, COUNT(events), 700, RATE, false);
    CHECK(loudness(&p, 0, 400, 50) > 2000.0, "the open one does not ring");
    CHECK(
        loudness(&p, 0, 560, 100) == 0.0,
        "the closed one did not end it: %.1f",
        loudness(&p, 0, 560, 100));
    play_end(&p);
}

static void
test_same_key(void)
{
    struct Event const events[] = {
        ON(0, 0, 69, 127), ON(200, 0, 69, 127), OFF(400, 0, 69), OFF(600, 0, 69)
    };
    struct Play p;

    printf("-- a key struck twice\n");
    play(&p, events, COUNT(events), 700, RATE, false);
    CHECK(loudness(&p, 0, 450, 100) > 7000.0, "its first end is not the end of both");
    CHECK(loudness(&p, 0, 620, 60) == 0.0, "its second end is not the end");
    play_end(&p);
}

static void
test_once_and_loop(void)
{
    struct Event const events[] = { PROGRAM(0, 0, 4), ON(0, 0, 69, 127) };
    struct Event const beat[] = { ON(0, 0, 69, 127), OFF(100, 0, 69) };
    struct Event const leaves[] = { ON(500, 0, 69, 127),
                                    OFF(700, 0, 69),
                                    PROGRAM(800, 0, 3),
                                    ON(800, 0, 69, 127),
                                    CONTROL(990, 0, 7, 10) };
    struct Play p;
    int beats = 0;

    printf("-- a sample's end, and a song's\n");
    play(&p, events, COUNT(events), 1500, RATE * 2, false);
    CHECK(loudness(&p, 0, 900, 90) > 7000.0, "it ends too soon");
    CHECK(loudness(&p, 0, 1005, 400) == 0.0, "it does not end");
    play_end(&p);

    play(&p, beat, COUNT(beat), 500, RATE * 5, true);
    for( int i = 0; i < 9; i++ )
        beats += loudness(&p, 0, i * 500 + 20, 60) > 7000.0 &&
                 loudness(&p, 0, i * 500 + 150, 300) == 0.0;
    CHECK(beats == 9, "%d of 9 rounds are where they belong", beats);
    CHECK(p.synth.stats.loops >= 9, "%d loops", p.synth.stats.loops);
    play_end(&p);

    /* Each round is the first again, whatever the song leaves its channel with, and what rings
     * into it from the one before is not made louder by that. */
    play(&p, leaves, COUNT(leaves), 1000, RATE * 4, true);
    for( int i = 1; i < 3; i++ )
    {
        CHECK(
            NEAR(
                decibels(loudness(&p, 0, i * 1000 + 550, 100), loudness(&p, 0, 550, 100)),
                0.0,
                0.1),
            "round %d is another one: %.2f dB",
            i,
            decibels(loudness(&p, 0, i * 1000 + 550, 100), loudness(&p, 0, 550, 100)));
        CHECK(
            loudness(&p, 0, i * 1000 + 10, 300) < 60.0,
            "%.1f rings",
            loudness(&p, 0, i * 1000 + 10, 300));
    }
    play_end(&p);
}

/* ---- the player ---- */

static void
install(
    struct ToriRS_MusicPlayer* player,
    int id,
    enum ToriRS_MusicSource source)
{
    struct Event const events[] = { ON(0, 0, 69, 127), OFF(100, 0, 69) };
    struct ToriRS_Sf2 font;
    struct RSCache_MusicSong* song;
    int const patch = 0;

    make_midi(events, COUNT(events), 200);
    song = ToriRS_MidiSong_New(g_midi.data, g_midi.size);
    assert(ToriRS_Sf2_Open(&font, g_font.data, g_font.size));
    ToriRS_Sf2_AddPreset(&font, 0, song->patches[0].notes, &player->bank, patch);
    ToriRS_Sf2_AddSamples(&font, &player->bank, patch);
    ToriRS_SoundBank_ResolvePatch(&player->bank, ToriRS_SoundBank_FindPatch(&player->bank, patch));
    ToriRS_SoundBank_RetainPatch(&player->bank, patch);
    ToriRS_Music_Installed(player, id, source, song, &patch, 1, NULL);
}

/* A tick; the last volume that a voice was told to go to, or -1. */
static int
tick(struct ToriRS_MusicPlayer* player)
{
    struct ToriRS_AudioQueue queue;
    struct ToriRS_AudioCommand commands[32];
    struct ToriRS_AudioFeedback feedback = { 0 };
    int count;
    int volume = -1;

    ToriRS_AudioQueue_Reset(&queue);
    ToriRS_Music_Tick(player, &feedback, &queue);
    count = ToriRS_AudioQueue_Drain(&queue, commands, COUNT(commands));
    for( int i = 0; i < count; i++ )
        if( commands[i].kind == TORIRS_AUDIO_CMD_VOICE_UPDATE )
            volume = commands[i].volume;
    return volume;
}

static void
test_player(void)
{
    struct ToriRS_MusicPlayer* const player = calloc(1, sizeof(*player));
    enum ToriRS_MusicSource source;
    int song = -1;
    int ticks = 0;
    int before = TORIRS_AUDIO_VOLUME_MAX;
    int at_half = -1;

    assert(player);
    printf("-- the player's fade in decibels\n");
    ToriRS_Music_Init(player);
    ToriRS_Music_SetGeneralMidi(player);

    /* Nothing plays: there is nothing to go down. */
    ToriRS_Music_RequestOld(player, 7, TORIRS_MUSIC_SOURCE_TRACK, true, 36, 7200);
    CHECK(
        ToriRS_Music_TakeLoadRequest(player, &song, &source) && song == 7,
        "the first does not load at once");
    install(player, 7, TORIRS_MUSIC_SOURCE_TRACK);
    tick(player);
    CHECK(player->stream_open && player->current_loop, "it does not play");

    ToriRS_Music_RequestOld(player, 8, TORIRS_MUSIC_SOURCE_TRACK, true, 36, 7200);
    while( !ToriRS_Music_TakeLoadRequest(player, &song, &source) && ticks < 1000 )
    {
        int const volume = tick(player);

        CHECK(volume <= before, "louder: %d after %d", volume, before);
        if( volume >= 0 )
            before = volume;
        if( ++ticks == 176 ) /* 36 steps of 5, of 72 */
            at_half = before;
        /* Another one asked for on the way: it is that one, and the fade goes on. */
        if( ticks == 200 )
            ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, true, 36, 7200);
    }
    CHECK(ticks == 360, "it took %d ticks", ticks);
    CHECK(song == 9, "song %d", song);
    CHECK(
        NEAR(decibels(at_half, 255.0), -18.0, 0.3), "half way: %.2f dB", decibels(at_half, 255.0));
    CHECK(
        NEAR(decibels(before, 255.0), -36.0, 1.0), "at the end: %.2f dB", decibels(before, 255.0));
    CHECK(player->current_song == -1, "it plays still");
    install(player, 9, TORIRS_MUSIC_SOURCE_TRACK);
    tick(player);

    /* A jingle at once, the same again from its beginning, and no song comes back by itself. */
    for( int i = 0; i < 2; i++ )
    {
        ToriRS_Music_RequestOld(player, 40, TORIRS_MUSIC_SOURCE_JINGLE, false, 0, 0);
        tick(player);
        CHECK(
            ToriRS_Music_TakeLoadRequest(player, &song, &source) && song == 40,
            "jingle, time %d",
            i);
        install(player, 40, TORIRS_MUSIC_SOURCE_JINGLE);
        tick(player);
        CHECK(player->current_song == 40 && !player->current_loop, "jingle, time %d", i);
    }
    {
        int16_t out[2 * RATE];

        ToriRS_MidiSynth_Render(&player->synth, out, RATE);
    }
    tick(player);
    CHECK(player->current_song == -1, "the jingle is not over");
    tick(player);
    CHECK(!player->has_request, "a song came back by itself");

    /* A song that is not repeated, over but for the ring of its last note, and asked for again
     * (a server that loops it): it begins at once. */
    ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, false, 0, 0);
    CHECK(ToriRS_Music_TakeLoadRequest(player, &song, &source), "it does not load");
    install(player, 9, TORIRS_MUSIC_SOURCE_TRACK);
    tick(player);
    {
        int16_t out[2 * RATE / 4];

        ToriRS_MidiSynth_Render(&player->synth, out, RATE / 4);
    }
    CHECK(player->current_song == 9 && !ToriRS_MidiSynth_Playing(&player->synth), "it is not over");
    ToriRS_Music_RequestOld(player, 11, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    tick(player);
    CHECK(
        ToriRS_Music_TakeLoadRequest(player, &song, &source) && song == 9,
        "it waits for a fade of nothing");

    /* The same while it plays: to its end, once more from its beginning, and that was it. */
    install(player, 9, TORIRS_MUSIC_SOURCE_TRACK);
    tick(player);
    ToriRS_Music_RequestOld(player, 11, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    CHECK(
        tick(player) == -1 && !ToriRS_Music_TakeLoadRequest(player, &song, &source),
        "it goes down");
    {
        int16_t out[2 * RATE / 4];

        ToriRS_MidiSynth_Render(&player->synth, out, RATE / 4);
        CHECK(
            ToriRS_MidiSynth_Playing(&player->synth) && player->synth.stats.loops == 1,
            "no second round");
        ToriRS_MidiSynth_Render(&player->synth, out, RATE / 4);
        CHECK(!ToriRS_MidiSynth_Playing(&player->synth), "a third round");
    }
    /* When the one in between has begun to fade it, it is a change like any other. */
    ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, false, 0, 0);
    tick(player);
    (void)ToriRS_Music_TakeLoadRequest(player, &song, &source);
    install(player, 9, TORIRS_MUSIC_SOURCE_TRACK);
    tick(player);
    ToriRS_Music_RequestOld(player, 11, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    tick(player);
    ToriRS_Music_RequestOld(player, 9, TORIRS_MUSIC_SOURCE_TRACK, false, 36, 7200);
    CHECK(player->fade_ticks > 0 && player->has_request, "the fade does not go on");
    ToriRS_Music_Free(player);
    free(player);
}

int
main(void)
{
    make_font();
    test_reader();
    test_song();
    test_note();
    test_channel();
    test_layers();
    test_envelope();
    test_oscillator();
    test_group();
    test_same_key();
    test_once_and_loop();
    test_player();
    printf("font_music_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
