/*
 * Native audio renders to the same bytes as the browser's.
 *
 * WebAssembly has no fused multiply-add; a native build that contracts a*b+c
 * into one rounds differently, and the sound effect synthesizer and the Vorbis
 * decoder (music patches, recorded samples) then make different bytes
 * natively than in the browser -- effect 8787 and every music track of
 * osrs242 did, until both files were compiled exact
 * (3rd/rscache/src/rscache_fp_exact_begin.h). This pins it: the hashes below
 * were made by the WASM build of this same program, and a native build must
 * reproduce them.
 *
 *   make -C src test-audio-bytes          (native: compares, prints timings)
 *
 * REGENERATING THE TABLE (after a deliberate change to what these render):
 *   make -C src PLATFORM=web OPT=1 audio-bytes-wasm   (builds it for node)
 *   cd src && node build_web_opt/audio_bytes_test.js .. --print
 * and paste the printed rows over k_pins. The table is the browser's; the
 * native build is held to it, never the other way round.
 *
 * Effects: rendered as TaskWorker_SoundRender renders them (file 0 of the
 * archive, decoded, trimmed, rendered). Songs: every patch sample the track
 * loads, Vorbis-decoded, as the music player loads them
 * (audio/tools/audio_songload.c); the MIDI synth after them is integer and
 * double arithmetic the two builds already agree on (checked 2026-12-01).
 */
#include "audio/tools/audio_songload.h"
#include "mem/torirs_mem.h"

#include <rscache.h>

#include "revisions/revisions.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

enum
{
    PIN_EFFECT = 1,
    PIN_SONG = 2,
};

struct Pin
{
    int what;
    int id;
    uint32_t hash; /* 0: renders nothing (absent, sample-only, silent) */
};

/* Made by the wasm build, 2026-12-01 (cache.osrs242). */
static struct Pin const k_pins[] = {
#include "audio_bytes_pins.inc"
};

static int const k_effects[] = { 1, 100, 357, 1000, 2000, 2500, 2727, 3000, 3220, 4000, 5000, 6000, 7000, 8000, 8787 };
static int const k_songs[] = { 0, 1, 2, 50, 100 };

static uint32_t
fnv(
    uint32_t h,
    void const* bytes,
    size_t size)
{
    uint8_t const* p = bytes;

    for( size_t i = 0; i < size; i++ )
    {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static double
now_ms(void)
{
#if defined(__EMSCRIPTEN__)
    return emscripten_get_now();
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

/* The hash of effect `id`'s render, and its best-of-`reps` render time. */
static uint32_t
effect_hash(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    int id,
    int reps,
    double* best_ms)
{
    struct RSCache_Dat2DiskArchive* archive =
        RSCache_Dat2DiskArchiveNewLoad(disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), id);
    struct RSCache_FileList* group = NULL;
    struct RSCache_SoundEffect* effect;
    char* record;
    int size;
    uint32_t h = 0;

    *best_ms = 0.0;
    if( !archive )
        return 0;
    record = archive->data;
    size = archive->data_size;
    if( archive->file_count > 1 )
    {
        group = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( group && group->file_count > 0 )
        {
            record = group->files[0];
            size = group->file_sizes[0];
        }
    }
    effect = RSCache_SoundIsSampleBlob(record, size) ? NULL : RSCache_SoundEffectNewDecode(profile, record, size);
    if( effect )
    {
        int delay = RSCache_SoundEffectTrim(effect);

        for( int r = 0; r < reps; r++ )
        {
            struct RSCache_SoundPcm pcm;
            double t0 = now_ms();
            double spent;

            memset(&pcm, 0, sizeof(pcm));
            if( RSCache_SoundEffectRender(profile, effect, &pcm) && pcm.sample_count > 0 )
            {
                int head[5] = { pcm.sample_count, pcm.sample_rate, pcm.loop_start, pcm.loop_end, delay };

                h = fnv(2166136261u, head, sizeof(head));
                h = fnv(h, pcm.samples, (size_t)pcm.sample_count);
            }
            spent = now_ms() - t0;
            if( r == 0 || spent < *best_ms )
                *best_ms = spent;
            RSCache_SoundPcmRelease(&pcm);
        }
        RSCache_SoundEffectFree(effect);
    }
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
    return h;
}

/* The hash of every patch sample song `id` loads, and the load's time. */
static uint32_t
song_hash(
    char const* cache,
    int id,
    double* ms)
{
    struct AudioSongLoad load;
    uint32_t h = 2166136261u;
    double t0 = now_ms();

    if( !AudioSongLoad_Open(&load, cache, "osrs242", AUDIO_SONG_TRACK, id) )
    {
        AudioSongLoad_Free(&load);
        *ms = 0.0;
        return 0;
    }
    *ms = now_ms() - t0;
    for( int i = 0; i < load.bank.sample_count; i++ )
    {
        struct ToriRS_SoundBankSample const* s = &load.bank.samples[i];
        int head[6] = { s->table, s->id, s->sound.sample_count, s->sound.sample_rate, s->sound.loop_start,
                        s->sound.loop_end };

        h = fnv(h, head, sizeof(head));
        if( s->samples && s->sound.sample_count > 0 )
            h = fnv(h, s->samples, (size_t)s->sound.sample_count * sizeof(int16_t));
    }
    AudioSongLoad_Free(&load);
    return h;
}

static int
pinned(
    int what,
    int id,
    uint32_t* hash)
{
    for( size_t i = 0; i < sizeof(k_pins) / sizeof(k_pins[0]); i++ )
        if( k_pins[i].what == what && k_pins[i].id == id )
        {
            *hash = k_pins[i].hash;
            return 1;
        }
    return 0;
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    int print = argc > 2 && strcmp(argv[2], "--print") == 0;
    char cache[1024];
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    int failures = 0;

    snprintf(cache, sizeof(cache), "%s/cache.osrs242", root);
    if( !RSCache_ProfileByName("osrs242", &profile) )
        return 2;
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(cache);
    if( !disk )
    {
        printf("audio_bytes_test: no cache at %s\n", cache);
        return 2;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    for( size_t i = 0; i < sizeof(k_effects) / sizeof(k_effects[0]); i++ )
    {
        double ms;
        uint32_t want = 0;
        uint32_t got = effect_hash(disk, &profile, k_effects[i], print ? 1 : 5, &ms);

        if( print )
        {
            printf("    { PIN_EFFECT, %d, 0x%08xu },\n", k_effects[i], got);
            continue;
        }
        if( !pinned(PIN_EFFECT, k_effects[i], &want) || want != got )
        {
            printf("FAIL effect %d: %08x, the browser's is %08x (%.3f ms, best of 5)\n", k_effects[i], got, want, ms);
            failures++;
        }
        else
            printf("   effect %d: %08x, %.3f ms (best of 5)\n", k_effects[i], got, ms);
    }
    for( size_t i = 0; i < sizeof(k_songs) / sizeof(k_songs[0]); i++ )
    {
        double ms;
        uint32_t want = 0;
        uint32_t got = song_hash(cache, k_songs[i], &ms);

        if( print )
        {
            printf("    { PIN_SONG, %d, 0x%08xu },\n", k_songs[i], got);
            continue;
        }
        if( !pinned(PIN_SONG, k_songs[i], &want) || want != got )
        {
            printf("FAIL song %d: %08x, the browser's is %08x (loaded in %.1f ms)\n", k_songs[i], got, want, ms);
            failures++;
        }
        else
            printf("   song %d samples: %08x, loaded in %.1f ms\n", k_songs[i], got, ms);
    }
    RSCache_Dat2DiskFree(disk);
    if( print )
        return 0;
    printf(failures ? "audio_bytes_test: %d failure(s)\n" : "audio_bytes_test: OK\n", failures);
    return failures ? 1 : 0;
}
