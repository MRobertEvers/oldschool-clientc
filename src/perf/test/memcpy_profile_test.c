/*
 * The memcpy and helper profiles as telemetry sources (perf/memcpy_profile.h),
 * against a golden: the lines the profiles printed before they were ported
 * (perf/test/memcpy_profile_golden.txt, from the pre-port torirs_perf.c run
 * through this same scenario), byte for byte; the self-meter counting them;
 * and nothing recorded or said with the source off.
 *
 *   make -C src test-memcpy-profile
 *
 * Built with TORIRS_MEMCPY_PROFILE and TORIRS_HELPER_PROFILE and the profile's
 * .c included, for its static note function. Sites are small synthetic
 * addresses dladdr cannot resolve, so the lines are the same on every machine.
 */
#define TORIRS_MEMCPY_PROFILE 1
#define TORIRS_HELPER_PROFILE 1
#include "perf/memcpy_profile.c"
#include "telemetry/telemetry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>

/* The link's --wrap partner: here, a plain copy. */
void*
__real_memcpy(void* dst, void const* src, size_t n)
{
    return memmove(dst, src, n);
}

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                          \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* The scenario the golden was taken from: the same calls, in the same order. */
static void
scenario(void)
{
    /* 30 memcpy sites (the dump keeps the heaviest 24), with two ties. */
    for( uint32_t s = 0; s < 30u; s++ )
    {
        uintptr_t const site = 0x1000u + (uintptr_t)s * 0x40u;
        uint32_t const calls = 1u + (s * 7u) % 13u;
        for( uint32_t c = 0; c < calls; c++ )
            memcpy_profile_note(site, (size_t)(16u + ((s * 37u + c) % 200u)));
    }
    memcpy_profile_note(0x1000u + 5u * 0x40u, 4096u);
    memcpy_profile_note(0x1000u + 6u * 0x40u, 4096u);
    for( int f = 0; f < 600; f++ )
        MemcpyProfile_Frame();
    /* A second window: the first dump cleared the table. */
    memcpy_profile_note(0x9000u, 12u);
    for( int f = 0; f < 600; f++ )
        MemcpyProfile_Frame();

    /* 50 helper sites over the 8 kinds (the dump keeps the heaviest 40), one
     * site reaching two kinds. */
    for( uint32_t s = 0; s < 50u; s++ )
    {
        uintptr_t const site = 0x20000u + (uintptr_t)s * 0x10u;
        uint32_t const kind = s % 8u;
        uint32_t const calls = 1u + (s * 11u) % 17u;
        for( uint32_t c = 0; c < calls; c++ )
            HelperProfile_Note(site, kind);
    }
    HelperProfile_Note(0x20000u, 3u);
    HelperProfile_Note(0x20000u, 3u);
    for( int f = 0; f < 600; f++ )
        HelperProfile_Frame();
}

/* Runs the scenario with stderr in a file; the file's bytes (malloc'd). */
static char*
captured(size_t* out_len)
{
    char path[] = "/tmp/memcpy_profile_test_XXXXXX";
    int const fd = mkstemp(path);
    int const saved = dup(2);
    FILE* f;
    long n;
    char* bytes;

    assert(fd >= 0);
    assert(saved >= 0);
    fflush(stderr);
    dup2(fd, 2);
    scenario();
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    f = fdopen(fd, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    bytes = malloc((size_t)n + 1u);
    assert(bytes);
    assert(fread(bytes, 1, (size_t)n, f) == (size_t)n);
    bytes[n] = '\0';
    fclose(f);
    unlink(path);
    *out_len = (size_t)n;
    return bytes;
}

static char*
golden(size_t* out_len)
{
    FILE* f = fopen("perf/test/memcpy_profile_golden.txt", "rb");
    long n;
    char* bytes;

    assert(f);
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    bytes = malloc((size_t)n + 1u);
    assert(bytes);
    assert(fread(bytes, 1, (size_t)n, f) == (size_t)n);
    bytes[n] = '\0';
    fclose(f);
    *out_len = (size_t)n;
    return bytes;
}

int
main(void)
{
    size_t got_len;
    size_t want_len;
    char* got;
    char* want;
    struct ToriTelemetrySnapshot snap;

    printf("TEST: on by default in their build; the lines are the pre-port profiles', byte for byte\n");
    unsetenv("TORIRS_TELEMETRY");
    unsetenv("TORIRS_TELEMETRY_ONLY");
    unsetenv("TORIRS_TELEMETRY_OFF");
    ToriTelemetry_Init();
    CHECK(TORI_TELEM_ON(MEMCPY_PROFILE), "memcpy_profile is on in its build");
    CHECK(TORI_TELEM_ON(HELPER_PROFILE), "helper_profile is on in its build");
    got = captured(&got_len);
    want = golden(&want_len);
    CHECK(got_len == want_len && memcmp(got, want, got_len) == 0,
        "the lines differ from the golden (%zu bytes, golden %zu):\n%s", got_len, want_len, got);

    printf("TEST: the self-meter counts every note and every line\n");
    ToriTelemetry_Snapshot(&snap);
    /* 204 copies noted in the first window and 1 in the second, and 25 + 2
     * lines said */
    CHECK(snap.src[TORI_TELEM_SRC_MEMCPY_PROFILE].events == 27u, "memcpy lines %llu",
        (unsigned long long)snap.src[TORI_TELEM_SRC_MEMCPY_PROFILE].events);
    CHECK(snap.src[TORI_TELEM_SRC_MEMCPY_PROFILE].hooks == 205u + 27u, "memcpy hooks %llu",
        (unsigned long long)snap.src[TORI_TELEM_SRC_MEMCPY_PROFILE].hooks);
    CHECK(snap.src[TORI_TELEM_SRC_HELPER_PROFILE].events == 49u, "helper lines %llu",
        (unsigned long long)snap.src[TORI_TELEM_SRC_HELPER_PROFILE].events);
    CHECK(snap.src[TORI_TELEM_SRC_MEMCPY_PROFILE].bytes > 0u && snap.src[TORI_TELEM_SRC_HELPER_PROFILE].bytes > 0u,
        "bytes counted");
    free(got);

    printf("TEST: off by name, nothing is recorded and nothing is said\n");
    setenv("TORIRS_TELEMETRY_OFF", "memcpy_profile,helper_profile", 1);
    ToriTelemetry_Init();
    CHECK(!TORI_TELEM_ON(MEMCPY_PROFILE) && !TORI_TELEM_ON(HELPER_PROFILE), "both off");
    got = captured(&got_len);
    CHECK(got_len == 0u, "said %zu bytes while off:\n%s", got_len, got);
    free(got);
    unsetenv("TORIRS_TELEMETRY_OFF");
    ToriTelemetry_Init();
    /* Off recorded nothing: back on, an empty window says only its header. */
    for( int f = 0; f < 599; f++ )
        MemcpyProfile_Frame();
    {
        uint64_t calls = 0;
        for( uint32_t i = 0; i < MEMCPY_PROFILE_SLOTS; i++ )
            calls += g_memcpy_sites[i].calls;
        CHECK(calls == 0u, "%llu copies recorded while off", (unsigned long long)calls);
    }

    free(want);
    if( g_failures )
    {
        printf("memcpy_profile_test: FAIL (%d)\n", g_failures);
        return 1;
    }
    printf("memcpy_profile_test: PASS\n");
    return 0;
}
