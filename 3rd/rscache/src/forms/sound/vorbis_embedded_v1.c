/*
 * vorbis_embedded_v1 — a sound effect archive's second group file: a
 * self-contained Vorbis sample, `u4 setupLength`, a setup header, then the
 * 20-byte sample header and laced packets (src/datatypes/sound_vorbis.h).
 *
 * Its setup is built, used and freed here and never replaces the shared one
 * the music samples table carries (vorbis_shared_v1, the music area's). The
 * decoder itself is src/datatypes/sound_vorbis.c; this form is only the
 * packaging around it.
 */

#include "sound_slots.h"

#include "../../datatypes/sound_vorbis.h"

#include <assert.h>
#include <stddef.h>

struct RSCache_AudioSample*
vorbis_embedded_v1_decode(
    const char* data,
    int data_size)
{
    const uint8_t* bytes = (const uint8_t*)data;
    struct RSCache_VorbisSetup* setup;
    struct RSCache_AudioSample* sample;
    int setup_size;

    if( data_size < 8 )
        return NULL;
    assert(data);
    setup_size = (int)(((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
                       ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3]);
    if( setup_size <= 0 || setup_size > data_size - 4 )
        return NULL;
    setup = RSCache_VorbisSetupNewDecode(data + 4, setup_size);
    if( !setup )
        return NULL;
    sample =
        RSCache_VorbisSampleNewDecode(setup, data + 4 + setup_size, data_size - 4 - setup_size);
    RSCache_VorbisSetupFree(setup);
    return sample;
}
