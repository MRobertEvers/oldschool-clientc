/*
 * Healthbar widths from the cache (config group 33).
 *
 * One question, and it is the server's rather than the client's: when a HEADBAR
 * block says "fill", what is that a fraction OF? The answer is the healthbar
 * type's own opcode 14, and the client divides by it -- so a server that picks
 * a bar and then scales the fill by some other number draws a bar that is right
 * in width and wrong in length.
 *
 * That is not hypothetical: the fill used to be scaled by the content constant
 * `^healthbar_standard_width` (30) for every npc, which was correct only
 * because every npc was also being given the 30-wide standard bar. Choosing the
 * bar by size (see `npc_headbar_id`) makes the two numbers different, and this
 * table is what keeps them in step.
 *
 * WHY THE CACHE AND NOT CONTENT. The widths are cache facts -- the same bytes
 * `src/game/rs_healthbar.h` reads at the other end -- and there are now five of
 * them rather than one. Restating them in the content tree would be five
 * numbers that can silently disagree with the records they describe, and the
 * failure would look like a bar that never quite fills. The one constant that
 * did (`^healthbar_standard_width`) is retired for exactly that reason; see
 * server/scripts/osrs243/player/configs/healthbar.constant.
 *
 * Only the width is kept. Sprites, padding, persistence and the fade are all
 * questions about DRAWING, which is the client's business; the server's only
 * stake in this record is the denominator.
 */

#include "torirs_server_servpack.h"
#include "mem/torirs_mem.h"
#include "torirs_server.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* By healthbar SLOT (torirs_server_idslot.h): a server-only healthbar folds
 * on past the highest client-range one. `g_healthbar_count` is the slots. */
static int* g_healthbar_widths;
static int g_healthbar_count;
static struct ToriRSServerIdSlots g_healthbar_slots;

void
ToriRSServer_HealthbarInfoFree(void)
{
    ToriMem_Free(ToriMem_ServerContent(), g_healthbar_widths);
    g_healthbar_widths = NULL;
    g_healthbar_count = 0;
    memset(&g_healthbar_slots, 0, sizeof(g_healthbar_slots));
}

int
ToriRSServer_HealthbarWidth(int id)
{
    /* class381's constructor default. A cache with no group 33, an id no record
     * covers, or a record with no opcode 14 all mean the same thing to the
     * client, so they mean the same thing here. */
    int slot = ToriRSServer_IdSlot(&g_healthbar_slots, id);

    if( !g_healthbar_widths || slot < 0 || slot >= g_healthbar_count )
        return TORIRSSERVER_HEALTHBAR_DEFAULT_WIDTH;
    return g_healthbar_widths[slot];
}

int
ToriRSServer_HealthbarInfoCount(void)
{
    return g_healthbar_count;
}

int
ToriRSServer_HealthbarInfoLoad(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int count;

    /* The server pack's client records: the merge of the tree, encoded by the
     * codec this decoder reads. */
    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR, &records) )
    {
        ToriRSServer_HealthbarInfoFree();
        return -1;
    }
    count = ToriRSServer_HealthbarInfoLoadRecords(&records);
    ToriRSServer_ServPackKindFree(&records);
    return count;
}

int
ToriRSServer_HealthbarInfoLoadRecords(const struct ToriRSServerKindRecords* records_in)
{
    struct ToriRSServerKindRecords records;

    assert(records_in);
    records = *records_in;
    ToriRSServer_HealthbarInfoFree();

    /* File ids are sparse, so the table is sized from the largest id rather
     * than from the file count -- through the id-to-slot mapping, so a
     * server-only healthbar is one more entry. */
    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_healthbar_slots);
    if( ToriRSServer_IdSlotsUsed(&g_healthbar_slots) <= 0 )
        return 0;

    g_healthbar_count = ToriRSServer_IdSlotsUsed(&g_healthbar_slots);
    g_healthbar_widths = (int*)ToriMem_Alloc(
        ToriMem_ServerContent(), (size_t)g_healthbar_count * sizeof(*g_healthbar_widths));
    assert(g_healthbar_widths);
    for( int i = 0; i < g_healthbar_count; i++ )
        g_healthbar_widths[i] = TORIRSSERVER_HEALTHBAR_DEFAULT_WIDTH;

    for( int i = 0; i < records.count; i++ )
    {
        int id = ToriRSServer_IdSlot(&g_healthbar_slots, records.ids[i]);
        struct RSCache_Dat2ConfigHealthbar entry;

        if( id < 0 || id >= g_healthbar_count || (int)records.sizes[i] <= 0 )
            continue;
        memset(&entry, 0, sizeof(entry));
        RSCache_Dat2ConfigHealthbarDecodeInplace(&entry, (char*)records.files[i], (int)records.sizes[i]);
        /* Presence, not value: an absent opcode 14 must keep the default, and
         * the decoder leaves the field at 0 either way. */
        if( entry.has_width && entry.width > 0 )
            g_healthbar_widths[id] = entry.width;
    }

    return g_healthbar_count;
}
