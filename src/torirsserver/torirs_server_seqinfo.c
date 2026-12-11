/*
 * Sequence names and priorities from the cache.
 *
 * Two questions, both about a sequence and neither about a *game rule*: what id
 * does this name have, and what priority does that id declare. Content names an
 * animation, this file resolves it, and the resolution is exact — the name has
 * to exist.
 *
 * There used to be a third thing here: a convention that built a sequence name
 * out of an npc's display name (`"Goblin"` -> `goblin_attack`) so the engine
 * could pick an animation for an npc content had not described. It is gone, and
 * the reasoning is worth keeping because it looked like a good idea for a long
 * time. It made the engine name content, which is the arrangement this server is
 * organised against; and it was wrong for most of the roster while being right
 * for the monsters anyone would spot-check, since the cache has no `man_attack`,
 * `woman_attack`, `guard_attack` or `duck_attack`. Every human swung with no
 * animation and nothing said so. What an undescribed npc gets now is the
 * content tree's own `[default]` block.
 *
 * A wrong sequence id is invisible — the client either plays nothing or plays
 * something unrelated, and neither looks like an error — which is the whole
 * reason resolution belongs somewhere a test can reach it.
 */

#include "torirs_server.h"
#include "mem/torirs_mem.h"
#include <assert.h>

#include "torirs_server_content.h"
#include "torirs_server_servpack.h"

#include <rscache.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct SeqName
{
    char* name;
    int id;
};

static struct SeqName* g_seqs;
static int g_seq_count;

/*
 * Animation priority, by sequence id.
 *
 * Indexed rather than searched because the gate runs on every swing, every
 * flinch and every emote — a linear scan over 14,000 records per animation is
 * the kind of cost that only shows up under load.
 *
 * `TORIRSSERVER_SEQ_PRIORITY_DEFAULT` is the reference client's own default for a
 * record that omits opcode 5, and it is also what an id past the end of the
 * table reports. That second case matters: a sequence named out of `seq.pack`
 * but absent from the cache would otherwise report 0 and lose every comparison,
 * which is a silent "this animation never plays" rather than an error.
 */
#define TORIRSSERVER_SEQ_PRIORITY_DEFAULT 5

/* g_seq_priority and g_seq_cycles are by seq SLOT (torirs_server_idslot.h):
 * a server-only seq folds on past the highest client-range one.
 * `g_seq_priority_count` is the slots in use. */
static uint8_t* g_seq_priority;
static int g_seq_priority_count;
static struct ToriRSServerIdSlots g_seq_slots;

/* The slot `seq_id` occupies, or -1. */
static int
seq_slot(int seq_id)
{
    int slot = ToriRSServer_IdSlot(&g_seq_slots, seq_id);

    return slot < g_seq_priority_count ? slot : -1;
}
/* Total frame length of each sequence, in client cycles (cache frame_lengths
 * summed): the client's own clock for when an action track ends. Indexed like
 * g_seq_priority; 0 when the record carries no frames. */
static int32_t* g_seq_cycles;

int
ToriRSServer_SeqInfoLoad(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int loaded;

    assert(pack);
    ToriRSServer_SeqInfoFree();

    /* The server pack's client records: the merge of the tree, encoded by the
     * codec this decoder reads. */
    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, &records) )
        return -1;
    loaded = ToriRSServer_SeqInfoLoadRecords(&records);
    ToriRSServer_ServPackKindFree(&records);

    /* OldSchool stopped writing debug names into sequence records, and rev 239
     * has none at all. That is not an error: pack/seq.pack names all 14,413 of
     * them, and ToriRSServer_SeqByName falls through to it. */
    fprintf(stderr, "torirsserver: sequence debug names loaded (%d named%s, %d priorities)\n", loaded,
            loaded ? "" : " — falling back to pack/seq.pack", g_seq_priority_count);
    return loaded;
}

const struct ToriRSServerIdSlots*
ToriRSServer_SeqInfoSlots(void)
{
    return &g_seq_slots;
}

int
ToriRSServer_SeqInfoLoadRecords(const struct ToriRSServerKindRecords* records_in)
{
    struct RSCache profile = RSCache_ProfileZero();
    struct ToriRSServerKindRecords records;
    int loaded = 0;

    assert(records_in);
    records = *records_in;
    ToriRSServer_SeqInfoFree();

    profile.game = RSCACHE_GAME_OLDSCHOOL;
    profile.epoch = RSCACHE_EPOCH_DAT2;
    profile.revision = TORIRSSERVER_CACHE_REVISION;

    /* Sized by the highest id present, not by the file count: the table is
     * indexed by sequence id and the ids are sparse. */
    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_seq_slots);
    g_seq_priority_count = ToriRSServer_IdSlotsUsed(&g_seq_slots);
    g_seq_priority =
        (uint8_t*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)g_seq_priority_count + 1);
    assert(g_seq_priority);
    memset(g_seq_priority, TORIRSSERVER_SEQ_PRIORITY_DEFAULT, (size_t)g_seq_priority_count);
    g_seq_cycles = (int32_t*)ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)g_seq_priority_count + 1, sizeof(*g_seq_cycles));
    assert(g_seq_cycles);

    g_seqs = (struct SeqName*)ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)records.count + 1, sizeof(*g_seqs));
    assert(g_seqs);
    for( int i = 0; i < records.count; i++ )
    {
        struct RSCache_Dat2ConfigSequence* seq =
            RSCache_Dat2ConfigSequenceNewDecodeProfile(
                &profile, (char*)records.files[i], (int)records.sizes[i]);

        if( !seq )
            continue;
        /* Probed once, not once per sequence in the archive. */
        static int seq_dump_want = -1;
        if( seq_dump_want < 0 )
        {
            char const* env = getenv("TORIRSSERVER_SEQ_DUMP");
            seq_dump_want = env ? atoi(env) : 0;
        }
        if( seq_dump_want > 0 )
        {
            int want = seq_dump_want;
            int id = records.ids[i];

            if( want > 0 && id >= want && id <= want + 9 )
            {
                int total = 0;
                for( int f = 0; f < seq->frame_count; f++ )
                    total += seq->frame_lengths ? seq->frame_lengths[f] : 0;
                fprintf(stderr,
                        "seqdump %d frames=%d cycles=%d ticks=%d loops=%d name=%s\n",
                        id, seq->frame_count, total, total / 30, seq->max_loops,
                        seq->debug_name ? seq->debug_name : "-");
            }
        }
        if( seq->debug_name && seq->debug_name[0] )
        {
            g_seqs[loaded].name = ToriMem_Strdup(ToriMem_ServerContent(), seq->debug_name);
            g_seqs[loaded].id = records.ids[i];
            loaded++;
        }
        /* The decoder zero-initialises, so a record that omits opcode 5
         * arrives as 0 rather than as the reference's default of 5. Taking
         * that number literally would make every un-prioritised animation
         * lose to every other one — the gate would then be a fancier way of
         * saying "the first animation of the tick wins". */
        if( seq_slot(records.ids[i]) >= 0 && seq->forced_priority > 0 )
            g_seq_priority[seq_slot(records.ids[i])] = (uint8_t)seq->forced_priority;
        if( seq_slot(records.ids[i]) >= 0 && seq->frame_lengths )
        {
            int32_t total = 0;
            for( int f = 0; f < seq->frame_count; f++ )
                total += seq->frame_lengths[f];
            g_seq_cycles[seq_slot(records.ids[i])] = total;
        }
        RSCache_Dat2ConfigSequenceFree(seq);
    }
    g_seq_count = loaded;
    return loaded;
}

void
ToriRSServer_SeqInfoFree(void)
{
    if( g_seqs )
    {
        for( int i = 0; i < g_seq_count; i++ )
            ToriMem_Free(ToriMem_ServerContent(), g_seqs[i].name);
        ToriMem_Free(ToriMem_ServerContent(), g_seqs);
    }
    g_seqs = NULL;
    g_seq_count = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_seq_priority);
    g_seq_priority = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_seq_cycles);
    g_seq_cycles = NULL;
    g_seq_priority_count = 0;
    memset(&g_seq_slots, 0, sizeof(g_seq_slots));
}

int
ToriRSServer_SeqLengthCycles(int seq_id)
{
    int slot = seq_slot(seq_id);

    if( slot < 0 || !g_seq_cycles )
        return 0;
    return g_seq_cycles[slot];
}

int
ToriRSServer_SeqPriority(int seq_id)
{
    int slot = seq_slot(seq_id);

    if( slot < 0 || !g_seq_priority )
        return TORIRSSERVER_SEQ_PRIORITY_DEFAULT;
    return g_seq_priority[slot];
}

int
ToriRSServer_SeqPriorityKnown(int seq_id)
{
    return seq_slot(seq_id) >= 0 && g_seq_priority != NULL;
}

/**
 * The id of a named sequence.
 *
 * Two sources, in order. A sequence record may carry a `debug_name`, which is the
 * cache naming itself and needs nothing else loaded — but OldSchool stopped
 * writing them, and rev 239 has none at all. The content tree's `pack/seq.pack`
 * is the other: 14,413 names, taken from the cache's own gameval index when it
 * was unpacked, and the same names the scripts are written against.
 *
 * Trying the record first keeps a cache that still has debug names working
 * without a content tree beside it.
 */
int
ToriRSServer_SeqByName(const char* name)
{
    assert(name);
    for( int i = 0; i < g_seq_count; i++ )
    {
        if( strcmp(g_seqs[i].name, name) == 0 )
            return g_seqs[i].id;
    }
    return ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_SEQ, name);
}
