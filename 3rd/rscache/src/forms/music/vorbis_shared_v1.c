#include "music_forms.h"

/*
 * vorbis_shared_v1: music samples (index 14) as one shared setup plus samples.
 *
 * Archive 0 is the Vorbis setup header (codebooks, floors, residues, mappings,
 * modes) for the whole table; archives 1..N are a 20-byte sample header and
 * length-laced audio packets decoded against it (src/datatypes/sound_vorbis.h).
 *
 * The decoder is the sound area's and is not duplicated here: this form only
 * names its entry points, so a revision can say "its music samples are packaged
 * this way" and a caller can reach the decoder through the slot. When the
 * sound area moves the Vorbis decoder into its own forms, these pointers move
 * with it.
 */

const struct RSCache_MusicSampleForm RSCACHE_VORBIS_SHARED_V1 = {
    .name = "vorbis_shared_v1",
    .setup_new_decode = RSCache_VorbisSetupNewDecode,
    .setup_free = RSCache_VorbisSetupFree,
    .sample_new_decode = RSCache_VorbisSampleNewDecode,
    .sample_decode_new = RSCache_VorbisSampleDecodeNew,
    .sample_decode_step = RSCache_VorbisSampleDecodeStep,
    .sample_decode_take = RSCache_VorbisSampleDecodeTake,
    .sample_decode_free = RSCache_VorbisSampleDecodeFree,
    .sample_free = RSCache_AudioSampleFree,
};
