/*
 * Two players in one world: the options on each other, Follow, and a trade
 * (content's interface_trade/osrs243/trade.rs2), through the packets a client sends.
 *
 * What it is mostly about: NO ITEM IS LOST OR DOUBLED. Every step ends in
 * trade_check_items, which counts each kind of item at both players -- what they carry
 * and what they have offered -- and in both save files, and compares it with what there
 * was at the start. The last part plays thousands of random steps, with logouts, lost
 * links and dying servers among them, and asks the same after every one.
 *
 * Included into torirs_server_world_selftest.c. Run alone with
 * TORIRSSERVER_SELFTEST_TRADE_ONLY=1; TORIRSSERVER_SELFTEST_TRADE_SEED and _STEPS choose
 * the random part.
 */

enum
{
    TRADE_KIND_COINS,
    TRADE_KIND_WHIP,
    TRADE_KIND_WHIP_NOTE,
    TRADE_KIND_CAPE, /* cannot be traded */
    TRADE_KIND_COUNT
};

struct TradeSelftest
{
    struct ToriRSServer* srv;
    struct ToriRSServerPlayer* a;
    struct ToriRSServerPlayer* b;
    int kinds[TRADE_KIND_COUNT];
    long long start[TRADE_KIND_COUNT];
    int inv_offer;
    int inv_pack;
    int varp_stage;
    int com_side;
    int com_offer;
    int com_accept;
    int com_accept2;
    int com_decline;
    int com_decline2;
    /** The next login is given the slot, and so the uid, of the session before it. */
    int same_place;
    /** The last lines each player was sent. */
    char told[2][4][160];
    int told_count[2];
};

static struct TradeSelftest g_trade_test;
static const char* const k_trade_kind_names[TRADE_KIND_COUNT] = {
    "coins", "abyssal_whip", "cert_abyssal_whip", "tzhaar_cape_fire"
};

static void
trade_message_heard(
    const struct ToriRSServerPlayer* player,
    const char* text,
    void* ctx)
{
    struct TradeSelftest* t = ctx;
    int const who = player == t->a ? 0 : player == t->b ? 1 : -1;

    if( who < 0 )
        return;
    snprintf(t->told[who][t->told_count[who] % 4], sizeof(t->told[who][0]), "%s", text);
    t->told_count[who]++;
}

static int
trade_was_told(
    const struct TradeSelftest* t,
    const struct ToriRSServerPlayer* player,
    const char* text)
{
    int const who = player == t->a ? 0 : 1;

    for( int i = 0; i < 4 && i < t->told_count[who]; i++ )
        if( strcmp(t->told[who][i], text) == 0 )
            return 1;
    return 0;
}

static void
trade_forget_messages(struct TradeSelftest* t)
{
    t->told_count[0] = 0;
    t->told_count[1] = 0;
}

static long long
trade_count_in(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player,
    int inv,
    int obj)
{
    struct ToriRSServerContainer* row = ToriRSServer_ContainerResolve(t->srv, player, inv);
    long long total = 0;

    assert(row);
    for( int i = 0; i < row->slots; i++ )
        if( row->items[i].obj_id == obj )
            total += row->items[i].count;
    return total;
}

static long long
trade_carried(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player,
    int kind)
{
    return trade_count_in(t, player, t->inv_pack, t->kinds[kind]) +
           trade_count_in(t, player, t->inv_offer, t->kinds[kind]);
}

/* How many of `kind` the save of `player` holds, in the pack and in the offer. */
static long long
trade_saved(
    struct TradeSelftest* t,
    const struct ToriRSServerPlayer* player,
    int kind)
{
    FILE* file = fopen(ToriRSServer_SavePath(player->account_name), "rb");
    char line[512];
    char want[64];
    long long total = 0;
    int in_items = 0;

    if( !file )
        return -1;
    snprintf(want, sizeof(want), " = %s ", k_trade_kind_names[kind]);
    while( fgets(line, sizeof(line), file) )
    {
        const char* at;

        if( line[0] == '[' )
            in_items =
                strncmp(line, "[inv]", 5) == 0 || strncmp(line, "[container.tradeoffer]", 22) == 0;
        else if( in_items && (at = strstr(line, want)) != NULL )
            total += atoll(at + strlen(want));
    }
    fclose(file);
    return total;
}

static int
trade_floor_count(
    struct TradeSelftest* t,
    int kind)
{
    int piles = 0;

    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
        if( t->srv->ground[i].active && t->srv->ground[i].obj_id == t->kinds[kind] &&
            t->srv->ground[i].owner_kind == TORIRSSERVER_GROUND_OWNER_PLAYER )
            piles++;
    return piles;
}

/* The point of the whole file. 1 when every count is what it was. */
static int
trade_check_items(
    struct TradeSelftest* t,
    const char* step)
{
    int good = 1;

    for( int kind = 0; kind < TRADE_KIND_COUNT; kind++ )
    {
        long long const now = trade_carried(t, t->a, kind) + trade_carried(t, t->b, kind);
        long long const saved = trade_saved(t, t->a, kind) + trade_saved(t, t->b, kind);

        if( now != t->start[kind] || saved != t->start[kind] || trade_floor_count(t, kind) )
            good = 0;
        SELFTEST_CHECK(
            now == t->start[kind],
            "%s: kind %d: %lld at the players, began with %lld",
            step,
            kind,
            now,
            t->start[kind]);
        SELFTEST_CHECK(
            saved == t->start[kind],
            "%s: kind %d: %lld in the saves, began with %lld",
            step,
            kind,
            saved,
            t->start[kind]);
        SELFTEST_CHECK(
            trade_floor_count(t, kind) == 0, "%s: kind %d: some on the floor", step, kind);
    }
    return good;
}

static int
trade_stage(
    struct TradeSelftest* t,
    const struct ToriRSServerPlayer* player)
{
    return ToriRSServer_Varp(player, t->varp_stage);
}

static void
trade_click(
    struct ToriRSServerPlayer* player,
    int component,
    int sub,
    int op)
{
    uint8_t body[16];
    struct WireIfButton button = { 0 };
    struct RsprotBuf w;

    button.component_id = component;
    button.sub = sub;
    button.object_id = WIRE_IF_OBJ_NONE;
    button.op = op;
    rsprot_buf_wrap(&w, body, sizeof(body));
    wire_in_if_button(&w, &button, 0);
    selftest_queue(player, PKTOUT_NAME_IF_BUTTONX, body, (int)w.wpos);
}

static void
trade_amount(
    struct ToriRSServerPlayer* player,
    int amount)
{
    uint8_t body[4];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, body, sizeof(body));
    rsprot_p4_1234(&w, amount);
    selftest_queue(player, PKTOUT_NAME_RESUME_P_COUNTDIALOG, body, (int)w.wpos);
}

static void
trade_player_op(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerPlayer* target,
    int op)
{
    uint8_t body[2];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, body, sizeof(body));
    wire_in_index(&w, ToriRSServer_WirePlayerIndex(target->pid));
    selftest_queue(player, PKTOUT_NAME_OPPLAYER1 + op - 1, body, (int)w.wpos);
}

static void
trade_walk(
    struct ToriRSServerPlayer* player,
    int x,
    int z)
{
    uint8_t body[5];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, body, sizeof(body));
    rsprot_p1(&w, 0);
    rsprot_p2_12(&w, x);
    rsprot_p2_12(&w, z);
    selftest_queue(player, PKTOUT_NAME_MOVE_GAMECLICK, body, (int)w.wpos);
}

static void
trade_close(struct ToriRSServerPlayer* player)
{
    selftest_queue(player, PKTOUT_NAME_CLOSE_MODAL, NULL, 0);
}

static void
trade_ticks(
    struct TradeSelftest* t,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        if( t->a->rebuild_scene_pending )
            ToriRSServer_WorldInput(t->a, PKTOUT_NAME_MAP_BUILD_COMPLETE, NULL, 0);
        if( t->b->rebuild_scene_pending )
            ToriRSServer_WorldInput(t->b, PKTOUT_NAME_MAP_BUILD_COMPLETE, NULL, 0);
        ToriRSServer_WorldTick(t->srv);
    }
}

static void
trade_place(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player,
    int x,
    int z)
{
    ToriRSServer_WorldSetActive(t->srv, player);
    selftest_park_player(t->srv, x, z);
    player->last_step_x = x - 1;
    player->last_step_z = z;
}

/* What [login,_] does for this. */
static void
trade_log_in(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player)
{
    ToriRSServer_WorldSetActive(t->srv, player);
    SELFTEST_CHECK(
        ToriRSServer_ScriptsRunProc(t->srv, "[proc,player_ops_login]", NULL, 0),
        "the options on other players are sent");
    SELFTEST_CHECK(
        ToriRSServer_ScriptsRunProc(t->srv, "[proc,trade_login]", NULL, 0), "a trade's login runs");
}

/* A session that ends, and the same character back from their save. `kill` is a server
 * that died: no [logout], no save, what was last written is what there is. */
static struct ToriRSServerPlayer*
trade_log_out_and_in(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player,
    int kill)
{
    char account[sizeof(player->account_name)];
    char name[sizeof(player->display_name)];
    char path[1024];
    int const x = player->x;
    int const z = player->z;
    struct ToriRSServerPlayer* back;
    int const was_a = player == t->a;
    int const slot = player->pid;

    snprintf(account, sizeof(account), "%s", player->account_name);
    snprintf(name, sizeof(name), "%s", player->display_name);
    snprintf(path, sizeof(path), "%s", ToriRSServer_SavePath(account));
    if( kill )
    {
        /* Nothing of this session is to reach the disk. */
        player->logout_trigger_ran = 1;
        player->save_after_exchange = 0;
        snprintf(player->account_name, sizeof(player->account_name), "%s", "nobody");
    }
    ToriRSServer_WorldRemovePlayer(t->srv, player);
    back = t->same_place ? ToriRSServer_WorldAddPlayerAt(t->srv, NULL, slot)
                         : ToriRSServer_WorldAddPlayer(t->srv, NULL);
    SELFTEST_CHECK(back != NULL, "%s is back", name);
    ToriRSServer_WorldPlayerInit(back);
    SELFTEST_CHECK(ToriRSServer_LoadPlayer(back, path), "%s's save reads", name);
    snprintf(back->account_name, sizeof(back->account_name), "%s", account);
    snprintf(back->display_name, sizeof(back->display_name), "%s", name);
    if( was_a )
        t->a = back;
    else
        t->b = back;
    trade_place(t, back, x, z);
    trade_log_in(t, back);
    return back;
}

static void
trade_save_both(struct TradeSelftest* t)
{
    SELFTEST_CHECK(
        ToriRSServer_SavePlayer(t->a, ToriRSServer_SavePath(t->a->account_name)),
        "the first saves");
    SELFTEST_CHECK(
        ToriRSServer_SavePlayer(t->b, ToriRSServer_SavePath(t->b->account_name)),
        "the second saves");
}

/* Both beside each other with known things in their packs, and that on disk. */
static void
trade_reset(
    struct TradeSelftest* t,
    int a_coins,
    int a_whips,
    int a_notes,
    int b_coins,
    int b_whips,
    int b_notes)
{
    for( int i = 0; i < 2; i++ )
    {
        struct ToriRSServerPlayer* player = i ? t->b : t->a;
        int const coins = i ? b_coins : a_coins;
        int const whips = i ? b_whips : a_whips;
        int const notes = i ? b_notes : a_notes;

        trade_close(player);
        trade_ticks(t, 1);
        SELFTEST_CHECK(trade_stage(t, player) == 0, "no trade is left over");
        selftest_clear_inv(player);
        ToriRSServer_ContainerMarkAll(ToriRSServer_ContainerResolve(t->srv, player, t->inv_offer));
        trade_place(t, player, 3222 + i, 3218);
        if( coins )
            selftest_give(player, t->kinds[TRADE_KIND_COINS], coins);
        if( notes )
            selftest_give(player, t->kinds[TRADE_KIND_WHIP_NOTE], notes);
        for( int n = 0; n < whips; n++ )
            selftest_give(player, t->kinds[TRADE_KIND_WHIP], 1);
    }
    for( int kind = 0; kind < TRADE_KIND_COUNT; kind++ )
        t->start[kind] = trade_carried(t, t->a, kind) + trade_carried(t, t->b, kind);
    trade_save_both(t);
    trade_ticks(t, 1);
    trade_forget_messages(t);
}

/* Both ask: the first a request, the second the answer. */
static void
trade_begin(
    struct TradeSelftest* t,
    const char* step)
{
    trade_player_op(t->a, t->b, 4);
    trade_ticks(t, 2);
    /* A request from an earlier step may still have stood: then this answered it. */
    if( trade_stage(t, t->a) == 0 )
        trade_player_op(t->b, t->a, 4);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 1 && trade_stage(t, t->b) == 1,
        "%s: the first window is open at both (%d, %d)",
        step,
        trade_stage(t, t->a),
        trade_stage(t, t->b));
}

static int
trade_slot_of(
    struct TradeSelftest* t,
    struct ToriRSServerPlayer* player,
    int kind)
{
    (void)t;
    return selftest_find(player, t->kinds[kind]);
}

/* To the second window: what is offered is offered, and the delay is over. */
static void
trade_accept_first(struct TradeSelftest* t)
{
    trade_ticks(t, 8);
    trade_click(t->a, t->com_accept, -1, 1);
    trade_click(t->b, t->com_accept, -1, 1);
    trade_ticks(t, 1);
}

static void
trade_expect_over(
    struct TradeSelftest* t,
    const char* step)
{
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 0 && trade_stage(t, t->b) == 0,
        "%s: the trade is over at both (%d, %d)",
        step,
        trade_stage(t, t->a),
        trade_stage(t, t->b));
    SELFTEST_CHECK(
        t->a->mainmodal_group <= 0 && t->b->mainmodal_group <= 0,
        "%s: no window is left (%d, %d)",
        step,
        t->a->mainmodal_group,
        t->b->mainmodal_group);
    for( int kind = 0; kind < TRADE_KIND_COUNT; kind++ )
        SELFTEST_CHECK(
            trade_count_in(t, t->a, t->inv_offer, t->kinds[kind]) == 0 &&
                trade_count_in(t, t->b, t->inv_offer, t->kinds[kind]) == 0,
            "%s: kind %d: nothing is left in an offer",
            step,
            kind);
    trade_check_items(t, step);
}

static void
selftest_player_follow(struct TradeSelftest* t)
{
    struct ToriRSServerPlayer* a = t->a;
    struct ToriRSServerPlayer* b = t->b;
    int trailed = 0;
    int moved = 0;

    fprintf(stderr, "ToriRSServer selftest: options on another player, and Follow\n");
    SELFTEST_CHECK(
        a->player_ops_shown == ((1u << 2) | (1u << 3) | (1u << 7)),
        "a login shows Follow, Trade with and Report, got %x",
        a->player_ops_shown);
    trade_place(t, a, 3222, 3218);
    trade_place(t, b, 3225, 3218);
    a->run_toggle = 0;
    b->run_toggle = 0;
    trade_ticks(t, 2);

    /* An option this client was not given. */
    trade_player_op(a, b, 2);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        a->interaction.kind == TORIRSSERVER_INTERACT_NONE && a->x == 3222,
        "a click on an option that is not shown does nothing");

    trade_player_op(a, b, 3);
    trade_ticks(t, 5);
    SELFTEST_CHECK(ToriRSServer_WorldInteractionIsFollow(&a->interaction), "still following");
    SELFTEST_CHECK(
        a->x == 3224 && a->z == 3218,
        "stands on the tile the other came from, 3224,3218, and not on theirs: %d,%d",
        a->x,
        a->z);
    /* One player's turn comes before the other's: a follower who goes first is a tile
     * further behind than one who goes second, as in the reference. Both stay on the
     * tiles the other one walked on, and neither ever beside or on them. */
    for( int second = 0; second < 2; second++ )
    {
        struct ToriRSServerPlayer* const ahead = second ? a : b;
        struct ToriRSServerPlayer* const behind = second ? b : a;
        int const want = second ? 2 : 3;

        trade_place(t, ahead, 3225, 3218);
        trade_place(t, behind, 3224, 3218);
        trade_ticks(t, 1);
        trade_player_op(behind, ahead, 3);
        trade_ticks(t, 2);
        trade_walk(ahead, 3225, 3226);
        moved = 0;
        trailed = 0;
        for( int i = 0; i < 12; i++ )
        {
            int const was_z = ahead->z;

            trade_ticks(t, 1);
            if( ahead->z == was_z || ahead->z < 3218 + want )
                continue;
            moved++;
            if( behind->x == 3225 && ahead->z - behind->z == want )
                trailed++;
        }
        SELFTEST_CHECK(
            moved >= 5 && trailed == moved,
            "trails %d tiles behind a walker: %d of %d ticks",
            want,
            trailed,
            moved);
        trade_ticks(t, 6);
        SELFTEST_CHECK(
            ahead->z == 3226 && behind->x == 3225 && behind->z == 3225,
            "and stands behind them when they stand: %d,%d",
            behind->x,
            behind->z);
    }
    /* A teleport in sight: to beside them, and not to where they left from. */
    ToriRSServer_WorldSetActive(t->srv, a);
    ToriRSServer_WorldTeleport(t->srv, 0, 3222, 3222);
    trade_ticks(t, 8);
    SELFTEST_CHECK(b->x == 3221 && b->z == 3222, "follows a teleport: %d,%d", b->x, b->z);
    trade_place(t, b, 3225, 3226);
    trade_walk(b, 3226, 3226);
    trade_ticks(t, 2);
    trade_player_op(a, b, 3);
    trade_ticks(t, 2);
    SELFTEST_CHECK(a->face_entity == TORIRSSERVER_FACE_PLAYER_BASE + b->pid, "and faces them");

    trade_walk(a, a->x - 2, a->z);
    trade_ticks(t, 3);
    SELFTEST_CHECK(
        a->interaction.kind == TORIRSSERVER_INTERACT_NONE, "a walk of one's own ends it");

    trade_player_op(a, b, 3);
    trade_ticks(t, 2);
    b->x += 60;
    ToriRSServer_WorldRefreshObservation(t->srv);
    trade_ticks(t, 3);
    SELFTEST_CHECK(
        a->interaction.kind == TORIRSSERVER_INTERACT_NONE, "someone out of sight is let go");
    trade_place(t, a, 3222, 3218);
    trade_place(t, b, 3225, 3218);
    trade_ticks(t, 2);
    trade_player_op(a, b, 3);
    trade_ticks(t, 2);
    SELFTEST_CHECK(ToriRSServer_WorldInteractionIsFollow(&a->interaction), "following again");
    b = trade_log_out_and_in(t, b, 0);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        a->interaction.kind == TORIRSSERVER_INTERACT_NONE,
        "someone who logged out is let go, and not taken up again when they are back");
}

/* Every way out, from each stage: 1 the first window, 2 accepted there, 3 the second
 * window, 4 accepted there. */
static void
selftest_trade_ends(struct TradeSelftest* t)
{
    static const char* const k_ends[] = { "decline",      "escape",
                                          "walk",         "click on the other",
                                          "lost link",    "server dies",
                                          "window taken", "both leave" };

    for( int stage = 1; stage <= 4; stage++ )
    {
        for( size_t end = 0; end < sizeof(k_ends) / sizeof(k_ends[0]); end++ )
        {
            char step[96];

            snprintf(step, sizeof(step), "%s at stage %d", k_ends[end], stage);
            trade_reset(t, 1000, 2, 5, 50, 3, 0);
            trade_begin(t, step);
            trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_WHIP), 4);
            trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_COINS), 4);
            trade_click(t->b, t->com_side, trade_slot_of(t, t->b, TRADE_KIND_WHIP), 1);
            trade_ticks(t, 1);
            SELFTEST_CHECK(
                trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_WHIP]) == 2 &&
                    trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_COINS]) == 1000 &&
                    trade_count_in(t, t->b, t->inv_offer, t->kinds[TRADE_KIND_WHIP]) == 1,
                "%s: the offers are in",
                step);
            /* A save in the middle holds everything once. */
            trade_save_both(t);
            trade_check_items(t, step);
            if( stage >= 3 )
                trade_accept_first(t);
            if( stage == 2 )
            {
                trade_ticks(t, 8);
                trade_click(t->b, t->com_accept, -1, 1);
                trade_ticks(t, 1);
            }
            if( stage == 4 )
            {
                trade_click(t->b, t->com_accept2, -1, 1);
                trade_ticks(t, 1);
            }
            SELFTEST_CHECK(
                trade_stage(t, t->b) == stage,
                "%s: stage %d is reached (%d)",
                step,
                stage,
                trade_stage(t, t->b));
            trade_forget_messages(t);
            switch( end )
            {
            case 0:
                trade_click(t->b, stage < 3 ? t->com_decline : t->com_decline2, -1, 1);
                break;
            case 1:
                trade_close(t->a);
                break;
            case 2:
                trade_walk(t->b, 3226, 3218);
                break;
            case 3:
                trade_player_op(t->a, t->b, 3);
                break;
            case 4:
                trade_log_out_and_in(t, t->b, 0);
                SELFTEST_CHECK(
                    trade_stage(t, t->a) == 0 &&
                        trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_COINS]) == 0,
                    "%s: the other has their own back at once",
                    step);
                break;
            case 5:
                trade_log_out_and_in(t, t->b, 1);
                trade_log_out_and_in(t, t->a, 1);
                break;
            case 6:
                ToriRSServer_WorldSetActive(t->srv, t->a);
                ToriRSServer_SendIfOpensub(
                    t->a,
                    ToriRSServer_Ids()->iface_gameframe,
                    TORIRSSERVER_COM_CHILD(ToriRSServer_Ids()->com_gameframe_mainmodal),
                    ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "equipment"),
                    0);
                break;
            case 7:
                trade_close(t->a);
                trade_close(t->b);
                break;
            default:
                break;
            }
            trade_ticks(t, 3);
            if( end == 6 )
            {
                SELFTEST_CHECK(t->a->mainmodal_group > 0, "%s: the new window stays", step);
                trade_close(t->a);
                trade_ticks(t, 1);
            }
            trade_expect_over(t, step);
            SELFTEST_CHECK(
                trade_carried(t, t->a, TRADE_KIND_COINS) == 1000 &&
                    trade_carried(t, t->a, TRADE_KIND_WHIP) == 2 &&
                    trade_carried(t, t->b, TRADE_KIND_WHIP) == 3,
                "%s: everybody has their own",
                step);
            if( end == 0 )
                SELFTEST_CHECK(
                    trade_was_told(t, t->a, "Other player declined trade."),
                    "%s: the other is told",
                    step);
        }
    }
}

/* An npc's blow shuts the window, and so ends the trade. */
static void
selftest_trade_hit(struct TradeSelftest* t)
{
    int const goblin = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_NPC, "goblin_unarmed_melee_1");
    int slot;
    int ticks = 0;

    trade_reset(t, 1000, 1, 0, 50, 2, 0);
    trade_begin(t, "a blow");
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_COINS), 4);
    trade_ticks(t, 1);
    slot = combat_reach_flag_spawn(t->srv, goblin, 3221, 3218);
    SELFTEST_CHECK(slot >= 0, "a goblin is beside them");
    if( slot < 0 )
        return;
    /* A new character has too little to live through it. */
    t->a->stat_level[TORIRSSERVER_STAT_HITPOINTS] = 99;
    t->a->stat_boosted[TORIRSSERVER_STAT_HITPOINTS] = 99;
    t->a->max_hitpoints = 99;
    t->a->hitpoints = 99;
    t->srv->npcs[slot].combat_target = t->a->pid;
    while( trade_stage(t, t->a) != 0 && ticks++ < 20 )
        trade_ticks(t, 1);
    SELFTEST_CHECK(ticks < 20, "its blow ends the trade");
    ToriRSServer_WorldNpcFree(t->srv, slot);
    trade_ticks(t, 2);
    trade_expect_over(t, "a blow");
}

static void
selftest_trade_rules(struct TradeSelftest* t)
{
    struct ToriRSServerContainer* row;
    int const cape = t->kinds[TRADE_KIND_CAPE];
    int slot;
    int whip_var;

    /* The request, its line, and nobody else's. */
    trade_reset(t, 1000, 1, 5, 50, 2, 0);
    trade_player_op(t->a, t->b, 4);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        trade_was_told(t, t->a, "Sending trade offer..."), "the one who asks is told so");
    SELFTEST_CHECK(
        trade_was_told(t, t->b, "First wishes to trade with you."), "the other is asked");
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 0 && trade_stage(t, t->b) == 0, "a request opens nothing");
    trade_player_op(t->a, t->b, 4);
    trade_ticks(t, 2);
    SELFTEST_CHECK(trade_stage(t, t->a) == 0, "nor does asking twice");
    /* Their place in the world goes to somebody else: the request does not. */
    trade_log_out_and_in(t, t->a, 0);
    trade_ticks(t, 2);
    trade_player_op(t->b, t->a, 4);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 0 && trade_stage(t, t->b) == 0,
        "a request ends with the session that made it");
    /* Nor does one go to whoever gets the place of the player it was for. */
    trade_log_out_and_in(t, t->a, 0);
    trade_log_out_and_in(t, t->b, 0);
    trade_ticks(t, 2);
    trade_player_op(t->a, t->b, 4);
    trade_ticks(t, 2);
    {
        int const pid = t->b->pid;

        t->same_place = 1;
        trade_log_out_and_in(t, t->b, 0);
        t->same_place = 0;
        SELFTEST_CHECK(t->b->pid == pid, "the place is given again");
    }
    trade_ticks(t, 2);
    trade_player_op(t->b, t->a, 4);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 0 && trade_stage(t, t->b) == 0,
        "a request ends with the session it was made to");

    /* A whole trade, both accepting in one tick both times; an item keeps its charges. */
    trade_reset(t, 1000, 1, 5, 50, 2, 0);
    slot = trade_slot_of(t, t->a, TRADE_KIND_WHIP);
    ToriRSServer_ItemSetVar(&t->a->inv[slot], t->kinds[TRADE_KIND_WHIP], 77);
    trade_begin(t, "a whole trade");
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_COINS), 5);
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_WHIP_NOTE), 5);
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_COINS), 5);
    trade_ticks(t, 1);
    trade_amount(t->a, 300);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_COINS]) == 300,
        "Offer-X offers the amount");
    trade_click(t->a, t->com_side, slot, 1);
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_WHIP_NOTE), 2);
    trade_click(t->b, t->com_side, trade_slot_of(t, t->b, TRADE_KIND_COINS), 3);
    trade_ticks(t, 1);
    trade_click(t->a, t->com_accept, -1, 1);
    trade_click(t->b, t->com_accept, -1, 1);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 1 && trade_stage(t, t->b) == 1,
        "Accept is shut for a moment after a change");
    trade_accept_first(t);
    SELFTEST_CHECK(
        trade_stage(t, t->a) == 3 && trade_stage(t, t->b) == 3,
        "both accept in one tick: the second window (%d, %d)",
        trade_stage(t, t->a),
        trade_stage(t, t->b));
    trade_click(t->a, t->com_offer, 0, 1);
    trade_click(t->b, t->com_side, 0, 4);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_COINS]) == 300 &&
            trade_stage(t, t->a) == 3,
        "the first window's clicks change nothing behind the second");
    trade_forget_messages(t);
    trade_click(t->a, t->com_accept2, -1, 1);
    trade_click(t->b, t->com_accept2, -1, 1);
    trade_click(t->a, t->com_accept2, -1, 1);
    trade_ticks(t, 1);
    trade_expect_over(t, "a whole trade");
    SELFTEST_CHECK(
        trade_was_told(t, t->a, "Accepted trade.") && trade_was_told(t, t->b, "Accepted trade."),
        "both are told that it is done");
    SELFTEST_CHECK(
        trade_carried(t, t->a, TRADE_KIND_COINS) == 710 &&
            trade_carried(t, t->b, TRADE_KIND_COINS) == 340,
        "the coins changed hands: %lld and %lld",
        trade_carried(t, t->a, TRADE_KIND_COINS),
        trade_carried(t, t->b, TRADE_KIND_COINS));
    SELFTEST_CHECK(
        trade_carried(t, t->b, TRADE_KIND_WHIP) == 3 &&
            trade_carried(t, t->b, TRADE_KIND_WHIP_NOTE) == 5,
        "so did the whip and the notes");
    whip_var = 0;
    for( int i = 0; i < TORIRSSERVER_INV_SLOTS; i++ )
        if( t->b->inv[i].obj_id == t->kinds[TRADE_KIND_WHIP] &&
            ToriRSServer_ItemGetVar(&t->b->inv[i], t->kinds[TRADE_KIND_WHIP]) == 77 )
            whip_var++;
    SELFTEST_CHECK(whip_var == 1, "the whip kept what was stored in it (%d)", whip_var);

    /* An offer that changes takes an acceptance back, in the same tick too. */
    trade_reset(t, 1000, 1, 0, 50, 2, 0);
    trade_begin(t, "a late change");
    trade_click(t->a, t->com_accept, -1, 1);
    trade_ticks(t, 1);
    SELFTEST_CHECK(trade_stage(t, t->a) == 2, "the first accepts");
    trade_click(t->b, t->com_accept, -1, 1);
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_COINS), 1);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        trade_stage(t, t->a) != 2 && trade_stage(t, t->a) == trade_stage(t, t->b),
        "an acceptance and a change in one tick leave both at one stage (%d, %d)",
        trade_stage(t, t->a),
        trade_stage(t, t->b));
    trade_close(t->a);
    trade_ticks(t, 2);
    trade_expect_over(t, "a late change");

    /* Taking back, and the red line at both. */
    trade_reset(t, 1000, 2, 0, 50, 2, 0);
    trade_begin(t, "taking back");
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_WHIP), 4);
    trade_ticks(t, 1);
    trade_click(t->a, t->com_offer, 1, 1);
    trade_ticks(t, 1);
    row = ToriRSServer_ContainerResolve(t->srv, t->a, t->inv_offer);
    SELFTEST_CHECK(
        row->items[1].obj_id < 0 && row->items[0].obj_id == t->kinds[TRADE_KIND_WHIP],
        "Remove takes the slot that was clicked and moves no other");
    SELFTEST_CHECK(
        ToriRSServer_VarbitGet(
            t->a,
            ToriRSServer_ContentSymbol(
                TORIRSSERVER_PACK_VARBIT, "varbit_trade_this_player_removed")) == 1 &&
            ToriRSServer_VarbitGet(
                t->b,
                ToriRSServer_ContentSymbol(
                    TORIRSSERVER_PACK_VARBIT, "varbit_trade_other_player_removed")) == 1,
        "both windows say that the trade was modified");
    trade_close(t->b);
    trade_ticks(t, 2);
    trade_expect_over(t, "taking back");

    /* What cannot be traded. */
    selftest_give(t->a, cape, 1);
    t->start[TRADE_KIND_CAPE] = 1;
    trade_save_both(t);
    trade_begin(t, "untradeable");
    trade_forget_messages(t);
    trade_click(t->a, t->com_side, trade_slot_of(t, t->a, TRADE_KIND_CAPE), 4);
    trade_ticks(t, 1);
    SELFTEST_CHECK(
        trade_count_in(t, t->a, t->inv_offer, cape) == 0 &&
            trade_was_told(t, t->a, "You can't trade this item."),
        "an untradeable item stays and says so");
    trade_close(t->b);
    trade_ticks(t, 2);
    trade_expect_over(t, "untradeable");

    /* No room, each way round: 28 whips against one. */
    for( int full_is_b = 0; full_is_b < 2; full_is_b++ )
    {
        const char* const step = full_is_b ? "the second is full" : "the first is full";

        trade_reset(t, 0, full_is_b ? 2 : 28, 0, 0, full_is_b ? 28 : 2, 0);
        trade_begin(t, step);
        trade_click(full_is_b ? t->a : t->b, t->com_side, 0, 1);
        trade_ticks(t, 1);
        trade_forget_messages(t);
        trade_accept_first(t);
        trade_ticks(t, 1);
        trade_expect_over(t, step);
        SELFTEST_CHECK(
            trade_was_told(
                t,
                full_is_b ? t->b : t->a,
                "You don't have enough inventory space for this trade.") &&
                trade_was_told(
                    t,
                    full_is_b ? t->a : t->b,
                    "Other player doesn't have enough inventory space for this trade."),
            "%s: both are told why",
            step);
    }

    /* A stack that would pass the limit. */
    trade_reset(t, INT32_MAX, 0, 0, 2, 0, 0);
    trade_begin(t, "stack limit");
    trade_click(t->b, t->com_side, 0, 1);
    trade_ticks(t, 1);
    trade_accept_first(t);
    trade_ticks(t, 1);
    trade_expect_over(t, "stack limit");
    SELFTEST_CHECK(
        trade_carried(t, t->a, TRADE_KIND_COINS) == INT32_MAX, "the full stack stays full");

    /* The pack fills while the offer is out: it waits in the offer until there is room. */
    trade_reset(t, 0, 2, 0, 0, 1, 0);
    trade_begin(t, "no way back");
    trade_click(t->a, t->com_side, 0, 4);
    trade_ticks(t, 1);
    for( int i = 0; i < 27; i++ )
        selftest_give(t->a, t->kinds[TRADE_KIND_WHIP], 1);
    t->start[TRADE_KIND_WHIP] += 27;
    trade_save_both(t);
    trade_close(t->a);
    trade_ticks(t, 2);
    trade_check_items(t, "no way back");
    SELFTEST_CHECK(
        trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_WHIP]) == 1,
        "the one there is no room for waits");
    trade_log_out_and_in(t, t->a, 0);
    trade_check_items(t, "no way back, logged in again");
    ToriRSServer_ContainerSet(ToriRSServer_ContainerResolve(t->srv, t->a, t->inv_pack), 5, -1, 0);
    t->start[TRADE_KIND_WHIP] -= 1;
    trade_save_both(t);
    trade_ticks(t, 2);
    SELFTEST_CHECK(
        trade_count_in(t, t->a, t->inv_offer, t->kinds[TRADE_KIND_WHIP]) == 0 &&
            t->a->inv[5].obj_id == t->kinds[TRADE_KIND_WHIP],
        "and comes back when there is");
    trade_check_items(t, "no way back, and back");
}

/* Anything at any moment. */
static void
selftest_trade_random(struct TradeSelftest* t)
{
    const char* seed_text = getenv("TORIRSSERVER_SELFTEST_TRADE_SEED");
    const char* steps_text = getenv("TORIRSSERVER_SELFTEST_TRADE_STEPS");
    uint32_t state = seed_text ? (uint32_t)strtoul(seed_text, NULL, 10) : 20261231u;
    int const steps = steps_text ? atoi(steps_text) : 6000;
    int opened = 0;
    int done = 0;
    int ended = 0;

    fprintf(
        stderr,
        "ToriRSServer selftest: %d random steps of two traders (seed %u)\n",
        steps,
        (unsigned)state);
    trade_reset(t, 2000000000, 3, 40, 1000000000, 20, 7);
    for( int i = 0; i < steps; i++ )
    {
        int const before = trade_stage(t, t->a);

        for( int act = 0; act < 3; act++ )
        {
            struct ToriRSServerPlayer* me;
            struct ToriRSServerPlayer* other;
            int pick;
            int slot;

            state = state * 1664525u + 1013904223u;
            me = (state >> 16) & 1 ? t->b : t->a;
            other = me == t->a ? t->b : t->a;
            pick = (int)((state >> 17) % 100);
            slot = (int)((state >> 24) % 29) - ((state >> 9) % 40 == 0);
            /* Who is trading seldom clicks the other one: that ends it. */
            if( pick < 14 && (trade_stage(t, me) == 0 || (state & 0xf000) == 0) )
                trade_player_op(me, other, 4);
            else if( pick < 36 )
                trade_click(me, t->com_side, slot, 1 + (int)((state >> 5) % 5));
            else if( pick < 46 )
                trade_click(me, t->com_offer, slot % 6, 1 + (int)((state >> 5) % 5));
            else if( pick < 52 )
                trade_amount(me, (int)(state >> 3) - 1000);
            else if( pick < 72 )
                trade_click(me, t->com_accept, -1, 1);
            else if( pick < 92 )
                trade_click(me, t->com_accept2, -1, 1);
            else if( pick < 93 )
                trade_click(me, t->com_decline, -1, 1);
            else if( pick < 94 )
                trade_click(me, t->com_decline2, -1, 1);
            else if( pick < 95 )
                trade_close(me);
            else if( pick < 96 )
                trade_walk(me, 3221 + (int)((state >> 6) % 4), 3218);
            else if( pick < 97 && (state & 0x300) == 0 )
                trade_log_out_and_in(t, me, 0);
            else if( pick < 98 && (state & 0x300) == 0 )
            {
                trade_log_out_and_in(t, me, 1);
                trade_log_out_and_in(t, other, 1);
            }
            else if( pick < 99 )
                ToriRSServer_SavePlayer(me, ToriRSServer_SavePath(me->account_name));
        }
        trade_ticks(t, 1 + (int)((state >> 11) % 3) * ((state >> 13) % 4 == 0) * 4);
        if( before == 0 && trade_stage(t, t->a) == 1 )
            opened++;
        if( before != 0 && trade_stage(t, t->a) == 0 )
            ended++;
        for( int who = 0; who < 2; who++ )
            for( int line = 0; line < 4 && line < t->told_count[who]; line++ )
                done += who == 0 && strcmp(t->told[who][line], "Accepted trade.") == 0;
        trade_forget_messages(t);
        SELFTEST_CHECK(
            (trade_stage(t, t->a) == 0) == (trade_stage(t, t->b) == 0),
            "step %d: both are trading or neither is (%d, %d)",
            i,
            trade_stage(t, t->a),
            trade_stage(t, t->b));
        if( !trade_check_items(t, "a random step") )
        {
            fprintf(stderr, "  stopped at step %d\n", i);
            break;
        }
    }
    fprintf(stderr, "  %d trades opened, %d done, %d ended\n", opened, done, ended);
    SELFTEST_CHECK(
        opened > steps / 60 && done > steps / 300,
        "the random steps do trade: %d opened, %d done",
        opened,
        done);
}

static void
selftest_player_trade(struct ToriRSServer* srv)
{
    struct TradeSelftest* t = &g_trade_test;
    int loaded = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir());

    if( !loaded )
        loaded = ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir_from_src());
    if( !loaded )
    {
        fprintf(stderr, "  SKIP  no compiled script pack\n");
        return;
    }
    memset(t, 0, sizeof(*t));
    t->srv = srv;
    t->a = srv->active_player;
    for( int kind = 0; kind < TRADE_KIND_COUNT; kind++ )
    {
        t->kinds[kind] =
            ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_OBJ, k_trade_kind_names[kind]);
        SELFTEST_CHECK(t->kinds[kind] >= 0, "%s resolves", k_trade_kind_names[kind]);
    }
    t->inv_offer = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INV, "tradeoffer");
    t->inv_pack = ToriRSServer_Ids()->inv_backpack;
    t->varp_stage = ToriRSServer_WorldVarp("varp_torirs_trade_stage");
    t->com_side = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "tradeside:side_layer");
    t->com_offer = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "trademain:your_offer");
    t->com_accept = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "trademain:accept");
    t->com_accept2 =
        ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "tradeconfirm:trade2accept");
    t->com_decline = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "trademain:decline");
    t->com_decline2 =
        ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, "tradeconfirm:trade2decline");
    SELFTEST_CHECK(
        t->varp_stage >= 0 && t->com_side > 0 && t->com_offer > 0 && t->com_accept > 0 &&
            t->com_accept2 > 0 && t->com_decline > 0 && t->com_decline2 > 0,
        "the trade's names resolve");
    selftest_clear_ground(srv);
    t->b = ToriRSServer_WorldAddPlayer(srv, NULL);
    SELFTEST_CHECK(t->b != NULL, "a second player joins");
    ToriRSServer_WorldPlayerInit(t->b);
    snprintf(t->a->account_name, sizeof(t->a->account_name), "%s", "tradetestone");
    snprintf(t->b->account_name, sizeof(t->b->account_name), "%s", "tradetesttwo");
    snprintf(t->a->display_name, sizeof(t->a->display_name), "%s", "First");
    snprintf(t->b->display_name, sizeof(t->b->display_name), "%s", "Second");
    ToriRSServer_MessageSink(trade_message_heard, t);
    trade_place(t, t->a, 3222, 3218);
    trade_place(t, t->b, 3223, 3218);
    trade_log_in(t, t->a);
    trade_log_in(t, t->b);
    trade_ticks(t, 3);

    selftest_player_follow(t);
    fprintf(stderr, "ToriRSServer selftest: a trade's rules\n");
    selftest_trade_rules(t);
    selftest_trade_hit(t);
    fprintf(stderr, "ToriRSServer selftest: every way out of a trade\n");
    selftest_trade_ends(t);
    selftest_trade_random(t);

    ToriRSServer_MessageSink(NULL, NULL);
    remove(ToriRSServer_SavePath("tradetestone"));
    remove(ToriRSServer_SavePath("tradetesttwo"));
}
