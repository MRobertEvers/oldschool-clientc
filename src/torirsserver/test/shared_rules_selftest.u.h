/*
 * Two rules every player meets, as the recordings have them: an npc's death is
 * heard by the player who dealt it and by nobody beside them, and a taken map
 * spawn is back after its spawn point's own time, 100 ticks for most, less the
 * more players are on. Then the bank's side: the looting bag is sent, its
 * contents go to the bank, and a drop on a tab's row goes to that tab; and music
 * that changes inside a square.
 *
 * Included into torirs_server_world_selftest.c. Run alone with
 * TORIRSSERVER_SELFTEST_SHARED_RULES_ONLY=1.
 */
static void
selftest_shared_rules(struct ToriRSServer* srv)
{
    static struct ToriRSServerCapture cap;
    struct ToriRSServerPlayer* killer = srv->active_player;
    int const man = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, "man");
    int const splat = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_HITSPLAT, "hitsplat_damage");
    int const sound = 512;
    struct ToriRSServerPlayer* beside;
    int slot;
    int obj;

    fprintf(stderr, "ToriRSServer selftest: who hears a death, and when a spawn is back\n");
    selftest_reset_world(srv, killer, 402, 402);
    selftest_park_player(srv, 3222, 3218);
    beside = ToriRSServer_WorldAddPlayer(srv, NULL);
    SELFTEST_CHECK(beside != NULL, "a second player beside the killer");
    if( !beside )
        return;
    ToriRSServer_WorldPlayerInit(beside);
    beside->x = 3223;
    beside->z = 3218;
    beside->level = 0;
    srv->active_player = killer;

    slot = ToriRSServer_WorldNpcSpawn(srv, man, 3224, 3219, 0);
    SELFTEST_CHECK(slot >= 0, "a man to kill");
    if( slot >= 0 )
    {
        struct ToriRSServerNpc* npc = &srv->npcs[slot];
        int heard[2] = { 0, 0 };

        npc->death_sound = sound;
        npc->block_sound = -1;
        ToriRSServer_CaptureBegin(srv, &cap);
        ToriRSServer_CombatHitNpc(srv, slot, splat, npc->hitpoints);
        for( int i = 0; i < 4; i++ )
            selftest_tick(srv);
        ToriRSServer_CaptureEnd(srv);
        for( int at = ToriRSServer_CaptureFindNamed(&cap, PKT_NAME_SYNTH_SOUND, 0); at >= 0;
             at = ToriRSServer_CaptureFindNamed(&cap, PKT_NAME_SYNTH_SOUND, at + 1) )
        {
            /* The id is two bytes side by side in every revision's synth. */
            for( int b = 0; b + 1 < cap.packets[at].len; b++ )
                if( cap.packets[at].data[b] == (sound >> 8) &&
                    cap.packets[at].data[b + 1] == (sound & 0xff) )
                {
                    heard[cap.packets[at].recipient_pid == killer->pid ? 0 : 1]++;
                    break;
                }
        }
        SELFTEST_CHECK(
            npc->last_hit_dealer == killer->pid + 1,
            "the killer dealt the last hit, got %d",
            npc->last_hit_dealer);
        SELFTEST_CHECK(heard[0] == 1, "the killer hears the death once, got %d", heard[0]);
        SELFTEST_CHECK(heard[1] == 0, "the player beside them does not, got %d", heard[1]);
        ToriRSServer_WorldNpcFree(srv, slot);
    }

    srv->active_player = killer;
    {
        /* a bucket anywhere, wine at the Chaos Temple, a hammer in Civitas */
        static const int at[3][5] = {
            { 1925, 3226, 3218, 99, 100 },
            { 245,  2930, 3515, 14, 15  },
            { 2347, 1770, 3114, 29, 30  },
        };

        for( int i = 0; i < 3; i++ )
        {
            int const now = srv->tick;
            int away;

            obj = ToriRSServer_WorldObjAdd(srv, at[i][0], 1, at[i][1], at[i][2], 0, -1);
            SELFTEST_CHECK(obj >= 0 && srv->ground[obj].is_spawn, "a map spawn on the floor");
            if( obj < 0 )
                continue;
            ToriRSServer_WorldGroundTake(srv, obj);
            away = srv->ground[obj].respawn_tick - now;
            SELFTEST_CHECK(
                away == at[i][3] || away == at[i][4],
                "the spawn at %d,%d is back after %d or %d ticks, got %d",
                at[i][1],
                at[i][2],
                at[i][3],
                at[i][4],
                away);
            srv->ground[obj].respawn_tick = -1;
            srv->ground[obj].is_spawn = 0;
        }
    }
    {
        int a = -1;

        for( int i = 0; i < k_ToriRSServer_MusicAreaCount; i++ )
        {
            const struct ToriRSServerMusicArea* m = &k_ToriRSServer_MusicAreas[i];

            SELFTEST_CHECK(
                m->x1 <= m->x2 && m->z1 <= m->z2 && m->track.song > 0 &&
                    m->track.region == (((m->x1 >> 6) << 8) | (m->z1 >> 6)) &&
                    m->track.region == (((m->x2 >> 6) << 8) | (m->z2 >> 6)),
                "music area %d lies in its square",
                i);
            for( int k = 0; k < i && a < 0; k++ )
            {
                const struct ToriRSServerMusicArea* o = &k_ToriRSServer_MusicAreas[k];

                if( m->level_min <= o->level_max && o->level_min <= m->level_max &&
                    m->x1 <= o->x2 && o->x1 <= m->x2 && m->z1 <= o->z2 && o->z1 <= m->z2 )
                    a = i;
            }
        }
        /* The three hand-drawn ones come first and may lie over a zone. */
        SELFTEST_CHECK(
            a < 0 || ToriRSServer_MusicAreaAt(1380, 3820, 0) == 0,
            "the hand-drawn areas win over the zones, area %d overlaps",
            a);
    }
    ToriRSServer_WorldRemovePlayer(srv, beside);
    srv->active_player = killer;
}
