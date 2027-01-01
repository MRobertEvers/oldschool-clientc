/*
 * Two rules every player meets, as the recordings have them: an npc's death is
 * heard by the player who dealt it and by nobody beside them, and a taken map
 * spawn is back after 100 ticks, less the more players are on.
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
    obj = ToriRSServer_WorldObjAdd(srv, 1925 /* bucket */, 1, 3226, 3218, 0, -1);
    SELFTEST_CHECK(obj >= 0 && srv->ground[obj].is_spawn, "a map spawn on the floor");
    if( obj >= 0 )
    {
        int const now = srv->tick;

        ToriRSServer_WorldGroundTake(srv, obj);
        SELFTEST_CHECK(
            srv->ground[obj].respawn_tick - now == 99 || srv->ground[obj].respawn_tick - now == 100,
            "with two players on it is back after 99 or 100 ticks, got %d",
            srv->ground[obj].respawn_tick - now);
        srv->ground[obj].respawn_tick = -1;
        srv->ground[obj].is_spawn = 0;
    }
    ToriRSServer_WorldRemovePlayer(srv, beside);
    srv->active_player = killer;
}
