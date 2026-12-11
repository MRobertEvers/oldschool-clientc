/*
 * Shared part of the font metrics forms (font_metrics_v1.c, font_metrics_v2.c):
 * 256 advance bytes and an ascent byte, at offsets the form states.
 */

#include "gfx_forms.h"

#include "../../datatypes/dat2_font_metrics.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static bool
font_metrics_get(
    const uint8_t* data,
    int data_size,
    int advance_base,
    int ascent_offset,
    int min_size,
    struct RSCache_Dat2FontMetrics* out)
{
    assert(data);
    assert(out);

    if( data_size < min_size )
        return false;

    memset(out, 0, sizeof(*out));
    for( int i = 0; i < 256; i++ )
        out->advance[i] = data[advance_base + i] & 0xFF;
    out->ascent = data[ascent_offset] & 0xFF;
    return true;
}
