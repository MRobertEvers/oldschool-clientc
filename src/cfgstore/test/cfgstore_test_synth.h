#ifndef CFGSTORE_TEST_CFGSTORE_TEST_SYNTH_H
#define CFGSTORE_TEST_CFGSTORE_TEST_SYNTH_H

/*
 * A CS2 config store built from a handful of records a test writes, for a
 * test with no cache that pins what an op does with a config: ParamTypes and
 * int enums, encoded as the cache encodes them (rscache's decoders read them,
 * as the boot's build does) and built with CfgStore_Build. Every other kind
 * is empty, so every other id answers the reference's defaults. Add records
 * in ascending id order per kind. Hand the store to the provider
 * (provider->cfgstore), which frees it.
 */

#include "cfgstore/cfgstore_build.h"

#include <rscache.h>
#include "revisions/revisions.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#define CFGSTORE_SYNTH_MAX 16
#define CFGSTORE_SYNTH_BYTES 512

/* The group packed as the boot's is (CfgStore_Group): the records end to
 * end in `bytes`, and where each ends. */
struct CfgStoreSynthGroup
{
    int count;
    int ids[CFGSTORE_SYNTH_MAX];
    uint32_t ends[CFGSTORE_SYNTH_MAX];
    char bytes[CFGSTORE_SYNTH_MAX * CFGSTORE_SYNTH_BYTES];
};

struct CfgStoreSynth
{
    struct CfgStoreSynthGroup params;
    struct CfgStoreSynthGroup enums;
};

static inline char*
cfgstore_synth_record(
    struct CfgStoreSynthGroup* g,
    int id)
{
    assert(g->count < CFGSTORE_SYNTH_MAX);
    assert(g->count == 0 || g->ids[g->count - 1] < id);
    g->ids[g->count] = id;
    return g->bytes + (g->count ? g->ends[g->count - 1] : 0u);
}

static inline void
cfgstore_synth_end(
    struct CfgStoreSynthGroup* g,
    char const* end)
{
    uint32_t const start = g->count ? g->ends[g->count - 1] : 0u;
    assert(end - (g->bytes + start) <= CFGSTORE_SYNTH_BYTES);
    g->ends[g->count] = (uint32_t)(end - g->bytes);
    g->count++;
}

static inline char*
cfgstore_synth_p4(
    char* p,
    int32_t v)
{
    p[0] = (char)(v >> 24);
    p[1] = (char)(v >> 16);
    p[2] = (char)(v >> 8);
    p[3] = (char)v;
    return p + 4;
}

/* A ParamType: an int one with its default, or a string one with its
 * default (NULL: none, the reference's null). */
static inline void
CfgStoreSynth_ParamInt(
    struct CfgStoreSynth* sy,
    int id,
    int default_int)
{
    char* p = cfgstore_synth_record(&sy->params, id);
    char* at = p;
    *at++ = 1;
    *at++ = 'i';
    *at++ = 2;
    at = cfgstore_synth_p4(at, default_int);
    *at++ = 0;
    cfgstore_synth_end(&sy->params, at);
}

static inline void
CfgStoreSynth_ParamString(
    struct CfgStoreSynth* sy,
    int id,
    char const* default_string)
{
    char* p = cfgstore_synth_record(&sy->params, id);
    char* at = p;
    *at++ = 1;
    *at++ = 's';
    if( default_string )
    {
        *at++ = 5;
        memcpy(at, default_string, strlen(default_string) + 1);
        at += strlen(default_string) + 1;
    }
    *at++ = 0;
    cfgstore_synth_end(&sy->params, at);
}

/* An enum of ints: its types and its keys and values in cache order. */
static inline void
CfgStoreSynth_EnumInts(
    struct CfgStoreSynth* sy,
    int id,
    char input_type,
    char output_type,
    int const* keys,
    int const* values,
    int n)
{
    char* p = cfgstore_synth_record(&sy->enums, id);
    char* at = p;
    *at++ = 1;
    *at++ = input_type;
    *at++ = 2;
    *at++ = output_type;
    *at++ = 6;
    *at++ = (char)(n >> 8);
    *at++ = (char)n;
    for( int i = 0; i < n; i++ )
    {
        at = cfgstore_synth_p4(at, keys[i]);
        at = cfgstore_synth_p4(at, values[i]);
    }
    *at++ = 0;
    cfgstore_synth_end(&sy->enums, at);
}

static inline struct CfgStore*
CfgStoreSynth_Build(struct CfgStoreSynth* sy)
{
    static struct RSCache profile;
    struct CfgStore_Input in;

    profile = RSCache_ProfileDat2Osrs242();
    memset(&in, 0, sizeof(in));
    in.profile = &profile;
    in.params = (struct CfgStore_Group){ sy->params.count, sy->params.ids, sy->params.bytes, sy->params.ends };
    in.enums = (struct CfgStore_Group){ sy->enums.count, sy->enums.ids, sy->enums.bytes, sy->enums.ends };
    return CfgStore_Build(&in, NULL);
}

#endif
