/*
 * The dense skeletal track (ToriDraw_SkeletalTrack) against the whole-array
 * bake, on every animaya the content tree dumps.
 *
 * The engine keeps a baked skeletal animation's palette and walkmerge locals
 * as each bone's distinct consecutive matrices plus a u16 run index per
 * (frame, bone). This bakes every animation both ways -- the dense track
 * through ToriDraw_SkeletalAnimFromRSCache, the reference through
 * RSCache_Dat2SkeletalBaseBake's [frame * bone * 16] arrays -- and requires
 * every (frame, bone) matrix of both tracks to read back the same BYTES. A
 * byte-identical matrix skins to a byte-identical vertex, so the dense form
 * cannot change a rendered pixel. It prints what each form holds.
 *
 * Usage: toridraw_skeletal_dense_test <osrs-content dir>
 */
#include "engine/toridraw_animation_from_rscache.h"

#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_framemap.h"
#include "datatypes/dat2_skeletalbase.h"
#include "toridraw_animation.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

static char*
read_file(
    const char* path,
    int* out_size)
{
    FILE* f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* data = malloc((size_t)n + 1);
    assert(data);
    size_t const got = fread(data, 1, (size_t)n, f);
    fclose(f);
    if( got != (size_t)n )
    {
        fprintf(stderr, "short read on %s\n", path);
        exit(1);
    }
    *out_size = (int)n;
    return data;
}

static int
track_matches(
    const struct ToriDraw_SkeletalTrack* track,
    const float* full,
    int frames,
    int bones)
{
    int bad = 0;
    for( int f = 0; f < frames; f++ )
        for( int b = 0; b < bones; b++ )
            if( memcmp(
                    ToriDraw_SkeletalTrackMatrix(track, f, b),
                    &full[((size_t)f * (size_t)bones + (size_t)b) * 16],
                    16 * sizeof(float)) != 0 )
                bad++;
    return bad;
}

int
main(int argc, char** argv)
{
    if( argc < 2 )
    {
        fprintf(stderr, "usage: %s <osrs-content dir>\n", argv[0]);
        return 2;
    }
    const char* content = argv[1];
    char path[1024];
    snprintf(path, sizeof(path), "%s/animayas", content);
    DIR* dir = opendir(path);
    if( !dir )
    {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }

    int anims = 0;
    int skipped = 0;
    size_t full_bytes = 0;
    size_t dense_bytes = 0;
    size_t worst_full = 0;
    size_t worst_dense = 0;
    int worst_id = -1;
    struct dirent* ent;
    while( (ent = readdir(dir)) != NULL )
    {
        int maya_file;
        if( sscanf(ent->d_name, "animaya_%d.animaya", &maya_file) != 1 )
            continue;
        int size = 0;
        snprintf(path, sizeof(path), "%s/animayas/%s", content, ent->d_name);
        char* data = read_file(path, &size);
        assert(data);
        struct RSCache_Dat2AnimMaya* maya =
            RSCache_Dat2AnimMayaNewDecode(maya_file << 16, data, size);
        free(data);
        if( !maya )
        {
            skipped++;
            continue;
        }
        snprintf(path, sizeof(path), "%s/framemaps/base_%d.base", content, maya->base_id);
        data = read_file(path, &size);
        if( !data )
        {
            skipped++;
            RSCache_Dat2AnimMayaFree(maya);
            continue;
        }
        struct RSCache_Dat2Framemap* fm = RSCache_Dat2FramemapNewDecodeCodec(
            maya->base_id, data, size, RSCACHE_CODEC_FRAMEMAP_V1);
        free(data);
        assert(fm);
        struct RSCache_Dat2SkeletalBase* base = RSCache_Dat2SkeletalBaseNewFromFramemap(fm);
        if( !base || base->bone_count <= 0 )
        {
            skipped++;
            if( base )
                RSCache_Dat2SkeletalBaseFree(base);
            RSCache_Dat2FramemapFree(fm);
            RSCache_Dat2AnimMayaFree(maya);
            continue;
        }

        int frames = 0;
        int bones = 0;
        float* palette = NULL;
        float* locals = NULL;
        RSCache_Dat2SkeletalBaseBake(maya, base, 0, &frames, &bones, &palette, &locals);
        struct ToriDraw_SkeletalAnim* sk =
            ToriDraw_SkeletalAnimFromRSCache(maya_file, maya, base, fm, 0);
        assert(sk);
        if( sk->frame_count != frames || sk->bone_count != bones )
        {
            fprintf(stderr, "FAIL animaya %d: %dx%d dense vs %dx%d full\n", maya_file,
                sk->frame_count, sk->bone_count, frames, bones);
            g_failures++;
        }
        else
        {
            int const bad_p = track_matches(&sk->palette, palette, frames, bones);
            int const bad_l = track_matches(&sk->locals, locals, frames, bones);
            if( bad_p || bad_l )
            {
                fprintf(stderr, "FAIL animaya %d: %d palette / %d locals matrices differ\n",
                    maya_file, bad_p, bad_l);
                g_failures++;
            }
        }
        size_t const full = 2 * (size_t)frames * (size_t)bones * 16 * sizeof(float);
        size_t const dense =
            ToriDraw_SkeletalTrackBytes(&sk->palette) + ToriDraw_SkeletalTrackBytes(&sk->locals);
        full_bytes += full;
        dense_bytes += dense;
        if( full > worst_full )
        {
            worst_full = full;
            worst_dense = dense;
            worst_id = maya_file;
        }
        anims++;

        ToriDraw_SkeletalAnimFree(sk);
        free(locals);
        free(palette);
        RSCache_Dat2SkeletalBaseFree(base);
        RSCache_Dat2FramemapFree(fm);
        RSCache_Dat2AnimMayaFree(maya);
    }
    closedir(dir);

    if( anims == 0 )
    {
        fprintf(stderr, "FAIL no animaya baked under %s\n", content);
        g_failures++;
    }
    if( g_failures )
    {
        fprintf(stderr, "toridraw_skeletal_dense_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf(
        "toridraw_skeletal_dense_test: ok, %d animations byte-identical (%d skipped); "
        "palette+locals %zu -> %zu bytes (%.1f%%); largest, animaya %d: %zu -> %zu\n",
        anims, skipped, full_bytes, dense_bytes,
        full_bytes ? 100.0 * (double)dense_bytes / (double)full_bytes : 0.0,
        worst_id, worst_full, worst_dense);
    return 0;
}
