/* Eagles' Peak -- real-trigger walk. Included from
 * torirs_server_world_selftest.c. Place the call immediately before a
 * selftest_reset_world. */

static int g_quest_eaglepeak_pass_failures;

static void
ep_pass(const char* step, const char* trigger, const char* observable)
{
    assert(step);
    assert(trigger);
    assert(observable);
    if( g_selftest_failures == g_quest_eaglepeak_pass_failures )
        fprintf(stderr, "PASS eaglespeak %s trigger=%s %s\n", step, trigger, observable);
    g_quest_eaglepeak_pass_failures = g_selftest_failures;
    fflush(stderr);
}

static int
ep_chatmenu(void)
{
    return ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "chatmenu:options");
}

static int
ep_state(const struct ToriRSServerPlayer* player, int varbit)
{
    assert(player);
    if( varbit < 0 )
        return -1;
    return ToriRSServer_VarbitGet(player, varbit);
}

static void
ep_release(struct ToriRSServer* srv, struct ToriRSServerPlayer* player)
{
    assert(srv);
    assert(player);
    ToriRSServer_WorldCloseModal(srv);
    if( player->active_script )
        ToriRSServer_ScriptsReleaseState(srv, player->active_script);
    player->active_script = NULL;
}

static void
ep_snap(struct ToriRSServer* srv, struct ToriRSServerPlayer* player, int level, int x, int z)
{
    assert(srv);
    assert(player);
    ToriRSServer_WorldTeleport(srv, level, x, z);
    if( player->rebuild_scene_pending )
        selftest_handle(player, PKTOUT_NAME_MAP_BUILD_COMPLETE, NULL, 0);
    selftest_tick(srv);
}

static void
ep_drain(struct ToriRSServer* srv, struct ToriRSServerPlayer* player, int stop_on_choice)
{
    int chatmenu = ep_chatmenu();
    int round;

    assert(srv);
    assert(player);
    for( round = 0; round < 200 && player->active_script; round++ )
    {
        int exec = player->active_script->execution;

        if( exec == SSVM_PAUSEBUTTON )
        {
            int uid;

            if( player->resume_button_count <= 0 )
                break;
            uid = player->resume_buttons[0];
            if( stop_on_choice && chatmenu > 0 && uid == chatmenu )
                return;
            if( !ToriRSServer_ScriptsResumeButton(srv, uid) )
                break;
        }
        else if( exec == SSVM_SUSPENDED || exec == SSVM_NPC_SUSPENDED ||
                 exec == SSVM_WORLD_SUSPENDED )
        {
            selftest_tick(srv);
        }
        else
        {
            break;
        }
    }
}

static void
ep_choose(struct ToriRSServer* srv, struct ToriRSServerPlayer* player, int row)
{
    int chatmenu = ep_chatmenu();

    assert(srv);
    assert(player);
    ep_drain(srv, player, 1);
    if( !player->active_script )
        return;
    player->last_slot = row;
    if( chatmenu > 0 )
        ToriRSServer_ScriptsResumeButton(srv, chatmenu);
}

static void
ep_talk(struct ToriRSServer* srv, struct ToriRSServerPlayer* player, int npc_type, int slot)
{
    assert(srv);
    assert(player);
    ep_release(srv, player);
    player->last_slot = -1;
    selftest_op(srv, SS_TRIGGER_OPNPC1, npc_type, -1, slot);
}

static int
ep_find_loc(int cx, int cz, int level, int loc_id, int radius)
{
    int dx;
    int dz;
    int slot;
    int s;

    slot = ToriRSServer_SceneFindLocId(cx, cz, level, loc_id);
    if( slot >= 0 )
        return slot;
    for( dx = -radius; dx <= radius; dx++ )
    {
        for( dz = -radius; dz <= radius; dz++ )
        {
            slot = ToriRSServer_SceneFindLocId(cx + dx, cz + dz, level, loc_id);
            if( slot >= 0 )
                return slot;
        }
    }
    for( s = ToriRSServer_SceneLocNext(-1); s >= 0; s = ToriRSServer_SceneLocNext(s) )
    {
        struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(s);

        if( !loc )
            break;
        if( !loc->active || loc->level != level || loc->loc_id != loc_id )
            continue;
        if( loc->x + loc->size_x <= cx - radius || loc->x > cx + radius )
            continue;
        if( loc->z + loc->size_z <= cz - radius || loc->z > cz + radius )
            continue;
        return s;
    }
    return -1;
}

static int
ep_ensure_npc(
    struct ToriRSServer* srv,
    int npc_type,
    int x,
    int z,
    int level,
    int* spawned)
{
    int slot;

    assert(srv);
    assert(spawned);
    slot = selftest_find_npc(srv, npc_type);
    if( slot >= 0 )
        return slot;
    slot = npc_spawn(srv, npc_type, x, z, level);
    *spawned = slot;
    return slot;
}

static void
ep_set_skill(struct ToriRSServerPlayer* player, int stat, int base, int boosted)
{
    assert(player);
    if( stat < 0 || stat >= TORIRSSERVER_STAT_COUNT )
        return;
    player->stat_level[stat] = base;
    player->stat_boosted[stat] = boosted;
}

static void
ep_use_on_loc(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int loc_id,
    int loc_slot,
    int obj_id)
{
    assert(srv);
    assert(player);
    ep_release(srv, player);
    player->last_useitem = obj_id;
    if( loc_slot >= 0 )
        selftest_op_loc(srv, SS_TRIGGER_OPLOCU, loc_id, -1, loc_slot);
    else
        selftest_op(srv, SS_TRIGGER_OPLOCU, loc_id, -1, -1);
    ep_drain(srv, player, 0);
    player->last_useitem = -1;
}

/*
 * The quest body (the books, the cavern, Asyff, the three feather rooms, the
 * door, the guard, the camp lesson and Charlie's hand-in) is not walked here
 * any more. This walk was written against the quest as first authored: its
 * rooms were entered through debugprocs (eaglepeakbooks / gold / bronze /
 * silver / door) that stood each one up at a fixed tile, and its pages were
 * invented. Eagles' Peak was rebuilt from RSProx index 4696 (content 547e28225,
 * 2026-11-30): every page and menu is the recording's, the three feather rooms
 * are per-player copies, and those debugprocs went with the invented pages
 * (eaglepeak_bmp.rs2). test/quests/eaglepeak.lua walks the rebuilt quest leg
 * by leg against the recording (and _eaglepeak_gold.lua the gold room's
 * recorded solve), which is the walk to read and extend.
 *
 * What stays is what this file can still state truthfully without a fixture:
 * the start's Hunter gate (27, boosts count), and the eyries after
 * completion (eyries.rs2: the desert boulder at 45 Strength, the jungle vine).
 */
static void
selftest_quest_eaglepeak(struct ToriRSServer* srv, struct ToriRSServerPlayer* player)
{
    int owned;
    int npc_charlie;
    int npc_boulder;
    int vb_quest;
    int vb_desert;
    int vb_jungle;
    int vb_vine;
    int obj_rope;
    int obj_stick;
    int loc_vine;
    int loc_slot;
    int stat_hunter;
    int stat_str;
    int charlie_slot;
    int boulder_slot;
    int spawned_charlie;
    int spawned_boulder;

    fprintf(stderr, "ToriRSServer selftest: quest_eaglepeak (Eagles' Peak)\n");
    fflush(stderr);
    g_quest_eaglepeak_pass_failures = g_selftest_failures;

    owned = 0;
    if( !srv->scripts_ok )
    {
        owned = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir());
        if( !owned )
            owned = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir_from_src());
    }
    SELFTEST_CHECK(srv->scripts_ok, "quest_eaglepeak selftest needs the compiled script pack");
    if( !srv->scripts_ok )
        return;

    srv->members_world = 1;
    npc_charlie = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, "eaglepeak_zookeeper_charlie");
    npc_boulder = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, "eaglepeak_desert_boulder");
    vb_quest = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_eaglepeak_quest");
    vb_desert = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_eaglepeak_unblocked_desert");
    vb_jungle = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_eaglepeak_unblocked_jungle");
    vb_vine = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARBIT, "varbit_eaglepeak_jungle_vine");
    obj_rope = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "rope");
    obj_stick = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, "hunting_teasing_stick");
    loc_vine = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_LOC, "eaglepeak_vines_patch");
    stat_hunter = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_STAT, "hunter");
    stat_str = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_STAT, "strength");

    SELFTEST_CHECK(npc_charlie > 0 && npc_boulder > 0 && vb_quest > 0 && vb_desert > 0 &&
                       vb_jungle > 0 && vb_vine > 0 && obj_rope > 0 && obj_stick > 0 &&
                       loc_vine > 0 && stat_hunter >= 0 && stat_str >= 0,
                   "quest_eaglepeak symbols should all resolve");
    if( npc_charlie <= 0 || vb_quest <= 0 || stat_hunter < 0 )
    {
        if( owned )
            ToriRSServer_ScriptsFree(srv);
        return;
    }

    spawned_charlie = -1;
    spawned_boulder = -1;
    player->godmode = 1;
    player->hitpoints = player->max_hitpoints > 0 ? player->max_hitpoints : 10;
    ToriRSServer_CombatSyncHitpoints(player);
    selftest_clear_inv(player);
    ToriRSServer_VarbitSetOn(srv, player, vb_quest, 0);

    ep_snap(srv, player, 0, 2607, 3264);
    charlie_slot = ep_ensure_npc(srv, npc_charlie, 2607, 3264, 0, &spawned_charlie);
    SELFTEST_CHECK(charlie_slot >= 0, "Charlie should spawn");
    if( charlie_slot < 0 )
        goto ep_done;

    ep_set_skill(player, stat_hunter, 26, 26);
    ep_talk(srv, player, npc_charlie, charlie_slot);
    ep_drain(srv, player, 0);
    ep_release(srv, player);
    SELFTEST_CHECK(ep_state(player, vb_quest) == 0, "Hunter 26 must refuse the start");
    ep_pass("hunter26-refuse", "OPNPC1 charlie", "eaglepeak_quest=0");

    ep_set_skill(player, stat_hunter, 20, 27);
    ep_talk(srv, player, npc_charlie, charlie_slot);
    ep_choose(srv, player, 1);
    ep_choose(srv, player, 1);
    ep_drain(srv, player, 0);
    ep_release(srv, player);
    SELFTEST_CHECK(ep_state(player, vb_quest) == 5, "boosted Hunter 27 must accept");
    ep_pass("start-boosted", "OPNPC1 charlie", "eaglepeak_quest=5");

    /* The eyries are the completed quest's: stood up as eyries.rs2's own
     * [debugproc,eaglepeakeyrie] does, at ^eaglepeak_complete. */
    if( obj_rope > 0 && obj_stick > 0 && npc_boulder > 0 && loc_vine > 0 )
    {
        SELFTEST_CHECK(ToriRSServer_ScriptsRunDebugproc(srv, "eaglepeakeyrie"),
                       "eaglepeakeyrie fixture");
        ep_drain(srv, player, 0);
        ep_release(srv, player);
        SELFTEST_CHECK(ep_state(player, vb_quest) == 40, "the eyrie fixture completes the quest");

        ep_set_skill(player, stat_str, 45, 45);
        boulder_slot = ep_ensure_npc(srv, npc_boulder, player->x + 2, player->z, player->level,
                                    &spawned_boulder);
        SELFTEST_CHECK(boulder_slot >= 0, "the desert boulder should spawn");
        if( boulder_slot >= 0 )
        {
            ep_talk(srv, player, npc_boulder, boulder_slot);
            ep_drain(srv, player, 0);
            ep_release(srv, player);
            SELFTEST_CHECK(ep_state(player, vb_desert) == 1, "Push boulder should unblock desert");
            ep_pass("desert-boulder", "OPNPC1 desert_boulder", "unblocked_desert=1");
        }
        if( selftest_count(player, obj_stick) < 1 )
            selftest_give(player, obj_stick, 1);
        loc_slot = ep_find_loc(player->x - 2, player->z, player->level, loc_vine, 4);
        SELFTEST_CHECK(loc_slot >= 0, "the eyrie fixture places the vines");
        if( loc_slot >= 0 )
        {
            ep_use_on_loc(srv, player, loc_vine, loc_slot, obj_stick);
            ep_use_on_loc(srv, player, loc_vine, loc_slot, obj_stick);
            ep_use_on_loc(srv, player, loc_vine, loc_slot, obj_stick);
            SELFTEST_CHECK(ep_state(player, vb_vine) >= 3 && ep_state(player, vb_jungle) == 1,
                           "three vine uses should unblock jungle");
            ep_pass("jungle-vine", "OPLOCU vines_patch", "unblocked_jungle=1");
        }
    }

ep_done:
    if( spawned_charlie >= 0 )
        ToriRSServer_WorldNpcFree(srv, spawned_charlie);
    if( spawned_boulder >= 0 )
        ToriRSServer_WorldNpcFree(srv, spawned_boulder);
    ToriRSServer_WorldNpcReap(srv);
    selftest_clear_inv(player);
    if( vb_quest > 0 )
        ToriRSServer_VarbitSetOn(srv, player, vb_quest, 0);
    if( vb_desert > 0 )
        ToriRSServer_VarbitSetOn(srv, player, vb_desert, 0);
    if( vb_jungle > 0 )
        ToriRSServer_VarbitSetOn(srv, player, vb_jungle, 0);
    if( vb_vine > 0 )
        ToriRSServer_VarbitSetOn(srv, player, vb_vine, 0);
    player->godmode = 0;
    ep_pass("cleanup", "WorldNpcFree", "spawns reaped");
    if( owned )
        ToriRSServer_ScriptsFree(srv);
}
