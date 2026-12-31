/*
 * What a booted server holds, as text: the dump servcache_equal_test.c's two
 * boots compare, and servcache_reload_test.c's two reloaded worlds. Every
 * symbol table, every npc def's numbers, every varp def, every loc def, the
 * info tables' counts, the varp mapping, the content error count, and the
 * spawn tables in roster and list order (an npc row's event by NAME).
 */
#include "servcache_dump.h"

#include "torirs_server.h"
#include "torirs_server_content.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct SymRow
{
    int id;
    const char* name;
};

static int
sym_row_cmp(
    const void* a,
    const void* b)
{
    const struct SymRow* x = a;
    const struct SymRow* y = b;

    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    return strcmp(x->name, y->name);
}

void
ServCacheDump_State(FILE* out)
{
    fprintf(out, "errors %d\n", ToriRSServer_ContentErrorCount());
    fprintf(out, "objinfo %d npcinfo %d locinfo %d structinfo %d structparams %d\n",
            ToriRSServer_ObjInfoCount(), ToriRSServer_NpcInfoCount(), ToriRSServer_LocInfoCount(),
            ToriRSServer_StructInfoCount(), ToriRSServer_StructInfoParamCount());
    fprintf(out, "locinfo params %d overlaid %d names %d sizes %d categories %d ops %d\n",
            ToriRSServer_LocInfoParamCount(), ToriRSServer_LocInfoParamOverlaidCount(),
            ToriRSServer_LocInfoNameCount(), ToriRSServer_LocInfoSizeCount(),
            ToriRSServer_LocInfoCategoryCount(), ToriRSServer_LocInfoOpCount());
    fprintf(out, "varp slots client_top %d server_count %d\n",
            ToriRSServer_VarpSlots()->client_top, ToriRSServer_VarpSlots()->server_count);
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        int count = ToriRSServer_ContentSymbolWalk((enum ToriRSServerPackKind)kind, -1, NULL,
                                                   NULL);

        fprintf(out, "symbols %d count %d bound %d\n", kind, count,
                ToriRSServer_ContentSymbolCount((enum ToriRSServerPackKind)kind));
        /* By id: a server cache's name table holds no file order, so the walk
         * order of `category` and `stat` is ids ascending, not pack/<rev>/<ns>.pack's
         * line order. Lookups are by name or id; the walk is compared as a set. */
        struct SymRow* rows = calloc((size_t)(count ? count : 1), sizeof(*rows));

        assert(rows);
        for( int i = 0; i < count; i++ )
        {
            const char* name = NULL;

            rows[i].id = -1;
            ToriRSServer_ContentSymbolWalk((enum ToriRSServerPackKind)kind, i, &rows[i].id, &name);
            rows[i].name = name ? name : "-";
        }
        qsort(rows, (size_t)count, sizeof(*rows), sym_row_cmp);
        for( int i = 0; i < count; i++ )
            fprintf(out, "sym %d %d %s %d\n", kind, rows[i].id, rows[i].name,
                    ToriRSServer_ContentSymbolIsMinted((enum ToriRSServerPackKind)kind,
                                                       rows[i].id));
        free(rows);
    }
    {
        int count = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_NPC, -1, NULL, NULL);
        const struct ToriRSServerNpcDef* d = ToriRSServer_ContentNpcDefault();

        fprintf(out, "npcdefault %d %d %d %d %d %d %d %d %d\n", d->hitpoints, d->attack,
                d->respawnrate, d->wanderrange, d->blockwalk, d->huntmode, d->huntrange,
                d->maxrange, d->attackrate);
        for( int i = 0; i < count; i++ )
        {
            int id = -1;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_NPC, i, &id, NULL);
            d = ToriRSServer_ContentNpc(id);
            if( !d )
                continue;
            fprintf(out,
                    "npc %d %s hp %d att %d str %d def %d mag %d rng %d resp %d timer %d dd %d "
                    "wr %d bw %d bs %d mr %d nm %d ts %d face %d hm %d hr %d mx %d gc %d ret %d "
                    "fm %d hb %d hs %d ar %d arng %d dt %d anims %d %d %d drop %d snd %d %d %d "
                    "params %d patrol %d mode %d/%d\n",
                    id, d->symbol ? d->symbol : "-", d->hitpoints, d->attack, d->strength,
                    d->defence, d->magic, d->ranged, d->respawnrate, d->timer, d->death_delay,
                    d->wanderrange, d->blockwalk, d->blocksight, d->moverestrict, d->nomove,
                    d->turnspeed, d->facing, (int)d->huntmode, d->huntrange, d->maxrange,
                    d->givechase, d->retaliate, d->forcemulti, d->healthbar, d->hitsplat,
                    d->attackrate, d->attackrange, d->damagetype, d->attack_anim,
                    d->defend_anim, d->death_anim, d->death_drop, d->attack_sound,
                    d->defend_sound, d->death_sound, d->param_count, d->patrol_count,
                    d->defaultmode, d->defaultmode_stated);
            for( int b = 0; b < TORIRSSERVER_PARAM_BONUS_COUNT; b++ )
                fprintf(out, " %d", d->bonus[b]);
            fprintf(out, "\n");
        }
    }
    {
        int count = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, -1, NULL, NULL);

        for( int i = 0; i < count; i++ )
        {
            int id = -1;
            const struct ToriRSServerVarpDef* v;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, i, &id, NULL);
            v = ToriRSServer_ContentVarp(id);
            fprintf(out, "varp %d slot %d", id, ToriRSServer_VarpSlot(id));
            if( v )
                fprintf(out, " %s %d %d %d %d %d %d", v->symbol ? v->symbol : "-", v->transmit,
                        v->protect, v->scope_perm, v->clientcode, v->wholewrite_allowed,
                        v->wholeread_allowed);
            fprintf(out, "\n");
        }
    }
    for( int i = 0;; i++ )
    {
        const struct ToriRSServerLocDef* l = ToriRSServer_ContentLocAt(i);

        if( !l )
            break;
        fprintf(out, "loc %d %s %d %d\n", l->loc_id, l->symbol ? l->symbol : "-", l->category,
                l->next_loc_stage);
    }
    /* The spawn tables, every row in order: an npc's roster position is its
     * static-spawn number and decides its slot, and ground objs stack in list
     * order. An npc row's event by NAME: its index is only a position in this
     * process's event table. */
    {
        int count = 0;
        const struct ToriRSServerMapNpcSpawn* npcs = ToriRSServer_ContentNpcSpawns(&count);

        fprintf(out, "npc spawns %d\n", count);
        for( int i = 0; i < count; i++ )
        {
            const char* event = npcs[i].event >= 0 ? ToriRSServer_ContentEventName(npcs[i].event)
                                                   : "-";

            fprintf(out, "spawn npc %d %d %d %d %d %s\n", i, npcs[i].npc_id, npcs[i].x,
                    npcs[i].z, npcs[i].level, event ? event : "(event without a name)");
        }
    }
    {
        int count = 0;
        const struct ToriRSServerMapObjSpawn* objs = ToriRSServer_ContentObjSpawns(&count);

        fprintf(out, "obj spawns %d\n", count);
        for( int i = 0; i < count; i++ )
            fprintf(out, "spawn obj %d %d %d %d %d %d\n", i, objs[i].obj_id, objs[i].count,
                    objs[i].x, objs[i].z, objs[i].level);
    }
}

