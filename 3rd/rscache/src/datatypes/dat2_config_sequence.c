#include "dat2_config_sequence.h"
#include "../rscache_alloc.h"

#include "../dat2disk.h"
#include "../forms/parts/opstream.h"
#include "../forms/seq/seq_forms.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// package net.runelite.cache.definitions.loaders;

// import lombok.Data;
// import lombok.experimental.Accessors;
// import lombok.extern.slf4j.Slf4j;
// import net.runelite.cache.definitions.SequenceDefinition;
// import net.runelite.cache.io.InputStream;

// @Accessors(chain = true)
// @Data
// @Slf4j
// public class SequenceLoader
// {
// 	public static final int REV_220_SEQ_ARCHIVE_REV = 1141;
// 	public static final int REV_226_SEQ_ARCHIVE_REV = 1268;

// 	private boolean rev220FrameSounds = true;
// 	private boolean rev226 = true;

// 	public SequenceLoader configureForRevision(int rev)
// 	{
// 		this.rev220FrameSounds = rev > REV_220_SEQ_ARCHIVE_REV;
// 		this.rev226 = rev > REV_226_SEQ_ARCHIVE_REV;
// 		return this;
// 	}

// 	public SequenceDefinition load(int id, byte[] b)
// 	{
// 		SequenceDefinition def = new SequenceDefinition(id);
// 		InputStream is = new InputStream(b);

// 		while (true)
// 		{
// 			int opcode = is.readUnsignedByte();
// 			if (opcode == 0)
// 			{
// 				break;
// 			}

// 			this.decodeValues(opcode, def, is);
// 		}

// 		return def;
// 	}

// 	private void decodeValues(int opcode, SequenceDefinition def, InputStream stream)
// 	{
// 		int var3;
// 		int var4;
// 		if (opcode == 1)
// 		{
// 			var3 = stream.readUnsignedShort();
// 			def.frameLengths = new int[var3];

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.frameLengths[var4] = stream.readUnsignedShort();
// 			}

// 			def.frameIDs = new int[var3];

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.frameIDs[var4] = stream.readUnsignedShort();
// 			}

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.frameIDs[var4] += stream.readUnsignedShort() << 16;
// 			}
// 		}
// 		else if (opcode == 2)
// 		{
// 			def.frameStep = stream.readUnsignedShort();
// 		}
// 		else if (opcode == 3)
// 		{
// 			var3 = stream.readUnsignedByte();
// 			def.interleaveLeave = new int[1 + var3];

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.interleaveLeave[var4] = stream.readUnsignedByte();
// 			}

// 			def.interleaveLeave[var3] = 9999999;
// 		}
// 		else if (opcode == 4)
// 		{
// 			def.stretches = true;
// 		}
// 		else if (opcode == 5)
// 		{
// 			def.forcedPriority = stream.readUnsignedByte();
// 		}
// 		else if (opcode == 6)
// 		{
// 			def.leftHandItem = stream.readUnsignedShort();
// 		}
// 		else if (opcode == 7)
// 		{
// 			def.rightHandItem = stream.readUnsignedShort();
// 		}
// 		else if (opcode == 8)
// 		{
// 			def.maxLoops = stream.readUnsignedByte();
// 		}
// 		else if (opcode == 9)
// 		{
// 			def.precedenceAnimating = stream.readUnsignedByte();
// 		}
// 		else if (opcode == 10)
// 		{
// 			def.priority = stream.readUnsignedByte();
// 		}
// 		else if (opcode == 11)
// 		{
// 			def.replyMode = stream.readUnsignedByte();
// 		}
// 		else if (opcode == 12)
// 		{
// 			var3 = stream.readUnsignedByte();
// 			def.chatFrameIds = new int[var3];

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.chatFrameIds[var4] = stream.readUnsignedShort();
// 			}

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.chatFrameIds[var4] += stream.readUnsignedShort() << 16;
// 			}
// 		}
// 		else if (opcode == 13 && !rev226)
// 		{
// 			var3 = stream.readUnsignedByte();

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.frameSounds.put(var4, this.readFrameSound(stream));
// 			}
// 		}
// 		else if (opcode == (rev226 ? 13 : 14))
// 		{
// 			def.animMayaID = stream.readInt();
// 		}
// 		else if (opcode == (rev226 ? 14 : 15))
// 		{
// 			var3 = stream.readUnsignedShort();

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				int frame = stream.readUnsignedShort();
// 				def.frameSounds.put(frame, this.readFrameSound(stream));
// 			}
// 		}
// 		else if (opcode == (rev226 ? 15 : 16))
// 		{
// 			def.animMayaStart = stream.readUnsignedShort();
// 			def.animMayaEnd = stream.readUnsignedShort();
// 		}
// 		else if (opcode == 17)
// 		{
// 			def.animMayaMasks = new boolean[256];

// 			var3 = stream.readUnsignedByte();

// 			for (var4 = 0; var4 < var3; ++var4)
// 			{
// 				def.animMayaMasks[stream.readUnsignedByte()] = true;
// 			}
// 		}
// 		else if (opcode == 18)
// 		{
// 			def.debugName = stream.readString();
// 		}
// 		else
// 		{
// 			log.warn("Unrecognized opcode {}", opcode);
// 		}
// 	}

// 	private SequenceDefinition.Sound readFrameSound(InputStream stream)
// 	{
// 		int id;
// 		int loops;
// 		int location;
// 		int retain;
// 		int weight = -1;
// 		if (!rev220FrameSounds)
// 		{
// 			int bits = stream.read24BitInt();
// 			location = bits & 15;
// 			id = bits >> 8;
// 			loops = bits >> 4 & 7;
// 			retain = 0;
// 		}
// 		else
// 		{
// 			id = stream.readUnsignedShort();
// 			if (rev226)
// 			{
// 				weight = stream.readUnsignedByte();
// 			}
// 			loops = stream.readUnsignedByte();
// 			location = stream.readUnsignedByte();
// 			retain = stream.readUnsignedByte();
// 		}

// 		if (id >= 1 && loops >= 1 && location >= 0 && retain >= 0)
// 		{
// 			return new SequenceDefinition.Sound(id, loops, location, retain, weight);
// 		}
// 		else
// 		{
// 			return null;
// 		}
// 	}
// }

/*
 * The decoders and the encoder are canonical forms now: src/forms/seq/
 * (seq_osrs_v1..v3, seq_rs2_v1..v2 over the parts in seq_parts.c), run by the
 * opcode-stream driver (src/forms/parts/opstream.h). What stays here is the
 * public API, forwarding to the form the profile's revision names
 * (`cache->rev->seq.seq`), and the record's lifetime.
 *
 * The era thresholds live in the header as RSCACHE_SEQUENCE_ARCHIVE_REV_220 /
 * _226, beside the codec ids; only the legacy-profile bridge below reads them.
 */

/* Codec id -> form. The codec ids are what profiles pin (`cache.codec[]`) and
 * what RSCache_Dat2ConfigSequenceCodecVersion still answers for its callers
 * (tools/cachepack, tests); nothing inside the library branches on them. */
static const struct
{
    int codec;
    const struct RSCache_OpForm* form;
} k_seq_codec_forms[] = {
    { RSCACHE_CODEC_SEQUENCE_V1, &seq_osrs_v1 },
    { RSCACHE_CODEC_SEQUENCE_V2, &seq_osrs_v2 },
    { RSCACHE_CODEC_SEQUENCE_V3, &seq_osrs_v3 },
    { RSCACHE_CODEC_SEQUENCE_RS2_530, &seq_rs2_v1 },
    { RSCACHE_CODEC_SEQUENCE_RS2_727, &seq_rs2_v2 },
};

#define SEQ_CODEC_FORM_COUNT ((int)(sizeof(k_seq_codec_forms) / sizeof(k_seq_codec_forms[0])))

static const struct RSCache_OpForm*
seq_form_for_codec(int codec_version)
{
    for( int i = 0; i < SEQ_CODEC_FORM_COUNT; i++ )
    {
        if( k_seq_codec_forms[i].codec == codec_version )
            return k_seq_codec_forms[i].form;
    }
    /* Not one of RSCACHE_CODEC_SEQUENCE_*. */
    assert(!"unknown sequence codec version");
    return NULL;
}

static int
seq_codec_for_form(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < SEQ_CODEC_FORM_COUNT; i++ )
    {
        if( k_seq_codec_forms[i].form == form )
            return k_seq_codec_forms[i].codec;
    }
    /* A revision's `seq.seq` slot names a form with no codec id. */
    assert(!"sequence form has no codec id");
    return RSCACHE_CODEC_SEQUENCE_V3;
}

/*
 * LEGACY-PROFILE BRIDGE -- delete when a NULL `cache->rev` is refused.
 *
 * A profile built by hand (many callers do: RSCache_ProfileZero plus fields)
 * has no revision table, so its form is derived the way the pre-forms code
 * derived its codec: the OldSchool game revision (220, 226) or, failing that,
 * the sequence group's archive revision against RuneLite's
 * SequenceLoader.configureForRevision thresholds, then any `cache.codec[]` pin.
 * Newest layout when nothing identifies the cache: every dat2 cache the client
 * ships decodes as v3, and a modern archive revision (a unix timestamp) sits
 * far above both thresholds anyway.
 */
static int
seq_legacy_profile_codec(const struct RSCache* cache)
{
    assert(cache);
    int derived = RSCACHE_CODEC_SEQUENCE_V3;

    if( !RSCache_RevisionAtLeastOsrs(
            cache, RSCACHE_TYPE_SEQUENCE, 220, RSCACHE_SEQUENCE_ARCHIVE_REV_220 + 1, true) )
        derived = RSCACHE_CODEC_SEQUENCE_V1;
    else if( !RSCache_RevisionAtLeastOsrs(
                 cache, RSCACHE_TYPE_SEQUENCE, 226, RSCACHE_SEQUENCE_ARCHIVE_REV_226 + 1, true) )
        derived = RSCACHE_CODEC_SEQUENCE_V2;

    return RSCache_CodecVersionOr(cache, RSCACHE_TYPE_SEQUENCE, derived);
}

/* The form a profile's sequences are laid out in: its revision's slot, or the
 * legacy bridge when the profile has no revision. */
static const struct RSCache_OpForm*
seq_form_for_profile(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
    {
        const struct RSCache_OpForm* form = cache->rev->seq.seq;
        assert(form);
        assert(form->record_size == sizeof(struct RSCache_Dat2ConfigSequence));
        return form;
    }
    return seq_form_for_codec(seq_legacy_profile_codec(cache));
}

int
RSCache_Dat2ConfigSequenceCodecVersion(const struct RSCache* cache)
{
    assert(cache);
    /* dat1 has no dat2 sequence codec (its one layout, seq_jag_v1, has no id):
     * the answer used to be V3, a layout a dat1 cache never contains. Every
     * caller asks about a dat2 profile or a hand-built one (epoch unset). */
    assert(cache->epoch != RSCACHE_EPOCH_DAT1);
    if( cache->rev )
        return seq_codec_for_form(seq_form_for_profile(cache));
    return seq_legacy_profile_codec(cache);
}

uint32_t
RSCache_Dat2ConfigSequenceEncodeCodec(
    const struct RSCache_Dat2ConfigSequence* def,
    int codec_version,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(def);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(seq_form_for_codec(codec_version), def, &buffer);
}

uint32_t
RSCache_Dat2ConfigSequenceEncode(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigSequence* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(cache);
    assert(def);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(seq_form_for_profile(cache), def, &buffer);
}

void
RSCache_Dat2ConfigSequenceFree(struct RSCache_Dat2ConfigSequence* def)
{
    if( !def )
        return;

    RSCache_Dat2ConfigSequenceFreeInplace(def);

    RSCACHE_FREE(def);
}

void
RSCache_Dat2ConfigSequenceFreeInplace(struct RSCache_Dat2ConfigSequence* def)
{
    if( !def )
        return;

    if( def->frame_ids )
    {
        RSCACHE_FREE(def->frame_ids);
    }
    if( def->frame_lengths )
    {
        RSCACHE_FREE(def->frame_lengths);
    }
    if( def->interleave_leave )
    {
        RSCACHE_FREE(def->interleave_leave);
    }
    if( def->chat_frame_ids )
    {
        RSCACHE_FREE(def->chat_frame_ids);
    }
    if( def->anim_maya_masks )
    {
        RSCACHE_FREE(def->anim_maya_masks);
    }
    if( def->debug_name )
    {
        RSCACHE_FREE(def->debug_name);
    }
    if( def->frame_sounds.frames )
    {
        RSCACHE_FREE(def->frame_sounds.frames);
    }
    if( def->frame_sounds.sounds )
    {
        RSCACHE_FREE(def->frame_sounds.sounds);
    }
    RSCACHE_FREE(def->blend_frames);
    RSCACHE_FREE(def->blend_intervals);
    RSCACHE_FREE(def->rs2_727_sound_volumes);
    RSCACHE_FREE(def->rs2_727_sound_rates);
    seq_params_clear(&def->rs2_727_params);
}

void
RSCache_Dat2ConfigSequenceSetDefaults(struct RSCache_Dat2ConfigSequence* sequence)
{
    assert(sequence);
    seq_set_defaults(sequence);
}

void
RSCache_Dat2ConfigSequenceDecodeProfile(
    struct RSCache_Dat2ConfigSequence* sequence,
    const struct RSCache* cache,
    char* data,
    int buffer_size)
{
    assert(cache);
    assert(sequence);
    struct RSCache_Buffer buffer = {
        .data = (uint8_t*)(data), .size = (uint32_t)(buffer_size), .position = 0
    };
    /* The form applies the defaults (its record_init) and sets `_consumed`. */
    RSCache_OpStreamDecode(seq_form_for_profile(cache), sequence, &buffer);
}

struct RSCache_Dat2ConfigSequence*
RSCache_Dat2ConfigSequenceNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    assert(cache);
    struct RSCache_Dat2ConfigSequence* def = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2ConfigSequence));
    assert(def);
    memset(def, 0, sizeof(struct RSCache_Dat2ConfigSequence));
    RSCache_Dat2ConfigSequenceDecodeProfile(def, cache, data, data_size);
    return def;
}

uint32_t
RSCache_Dat2ConfigSequenceEncodeBound(const struct RSCache_Dat2ConfigSequence* def)
{
    /*
     * Every part measured from the record at the widest any dat2 sequence form
     * writes it (Fix 3: it used to be a flat 512 plus per-entry guesses, which
     * the dense frame-sound lists, a full interleave table plus a full mask
     * table, and the 727 modifiers all overran).
     */
    assert(def);
    uint32_t need = 1u; /* terminator */

    /* Scalars and flags, every opcode that has no list: 2 (3), 4 (1), 5 (2),
     * 6 (3), 7 (3), 8..11 (2 each), maya id (5), maya range (5), vertical
     * offset (2), 19 (1), RS2 14/15/16/18 (1 each). 48 covers them. */
    need += 48u;
    /* 1: u16 count, then a u16 length and two u16 halves per frame. */
    if( def->frame_count > 0 )
        need += 3u + (uint32_t)def->frame_count * 6u;
    else
        need += 3u;
    /* 3: u8 count, then u8 each (the 9999999 sentinel is not written). */
    if( def->interleave_leave )
    {
        uint32_t count = 0;
        while( def->interleave_leave[count] != 9999999 )
            count++;
        need += 2u + count;
    }
    /* 12: u8 count, then two u16 halves per id. */
    need += 2u + (uint32_t)(def->chat_frame_id_count > 0 ? def->chat_frame_id_count : 0) * 4u;
    /* 17: u8 count, then one u8 per set mask. */
    if( def->anim_maya_masks )
        need += 2u + 256u;
    /* 18: NUL-terminated. */
    if( def->debug_name )
        need += 2u + (uint32_t)strlen(def->debug_name);
    /* Frame sounds, the widest of: a dense positional list (v1/v2: up to 6
     * bytes per frame up to the highest), RS2's nested table (a count byte per
     * frame up to the highest, 3 bytes for a frame's first entry, 2 per
     * alternative), or a framed list (2 for the frame + up to 6 per entry).
     * Their sum bounds each. */
    {
        int highest = seq_sound_highest_frame(&def->frame_sounds);
        need += 4u + (uint32_t)(highest + 1) * 6u + (uint32_t)def->frame_sounds.count * 8u;
    }
    /* v3 100: u8 count, then two u16 per entry. */
    need += 2u + (uint32_t)(def->blend_count > 0 ? def->blend_count : 0) * 4u;
    /* RS2-727 19 and 20: one opcode per entry. */
    need += (uint32_t)def->rs2_727_sound_volume_count * 3u;
    need += (uint32_t)def->rs2_727_sound_rate_count * 6u;
    /* RS2-727 249: the shared params bound, plus the code. */
    need += 1u + RSCache_BufferParamsBound(&def->rs2_727_params);
    return need;
}
