/*
 * Every main modal mounts with a shape (ToriRSServer_SendIfOpensub): the bank
 * with the tall one, a screen whose script names none with the small one even
 * right after a bank, and a screen that names its own with that one alone.
 *
 * Included into torirs_server_world_selftest.c. Run alone with
 * TORIRSSERVER_SELFTEST_MAINMODAL_ONLY=1.
 */

/* The shapes a capture tells the client before its first mount: how many,
 * and the last one's two numbers. */
static int
mainmodal_selftest_shapes(
    struct ToriRSServer* srv,
    struct ToriRSServerCapture const* cap,
    int* out_colour,
    int* out_trans)
{
    int const mount = ToriRSServer_CaptureFindNamed(cap, PKT_NAME_IF_OPENSUB, 0);
    int told = 0;

    SELFTEST_CHECK(mount >= 0, "the screen was mounted");
    for( int i = 0; i < mount; i++ )
    {
        char types[24];
        int argv[2] = { 0, 0 };
        int argc = 0;
        int script = -1;

        if( cap->packets[i].name != PKT_NAME_RUNCLIENTSCRIPT )
            continue;
        if( !ToriRSServer_WireReadRunClientscript(
                srv->wire,
                cap->packets[i].data,
                cap->packets[i].len,
                types,
                (int)sizeof(types),
                argv,
                2,
                &argc,
                &script) )
            continue;
        if( argc != 2 || (script != 917 && script != 2524) )
            continue;
        told++;
        *out_colour = argv[0];
        *out_trans = argv[1];
    }
    return told;
}

static void
selftest_mainmodal_shape(struct ToriRSServer* srv)
{
    static struct ToriRSServerCapture cap;
    struct ToriRSServerPlayer* player = srv->active_player;
    int const slot = ToriRSServer_PlayerMainmodal(player);
    int const shop = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_INTERFACE, "shopmain");
    int const own[2] = { 0, 150 };
    int colour = 0;
    int trans = 0;
    int told;

    fprintf(stderr, "ToriRSServer selftest: the shape of the main modal\n");
    SELFTEST_CHECK(shop > 0, "shopmain is an interface");

    ToriRSServer_CaptureBegin(srv, &cap);
    ToriRSServer_BankOpen(srv);
    ToriRSServer_CaptureEnd(srv);
    told = mainmodal_selftest_shapes(srv, &cap, &colour, &trans);
    SELFTEST_CHECK(
        told == 1 && colour == -1 && trans == -2,
        "the bank is told tall once, (-1, -2): %d told, last (%d, %d)",
        told,
        colour,
        trans);
    ToriRSServer_BankClose(srv);

    ToriRSServer_CaptureBegin(srv, &cap);
    ToriRSServer_SendIfOpensub(player, slot >> 16, slot & 0xffff, shop, 0);
    ToriRSServer_CaptureEnd(srv);
    told = mainmodal_selftest_shapes(srv, &cap, &colour, &trans);
    SELFTEST_CHECK(
        told == 1 && colour == -1 && trans == -1,
        "a shop after a bank is told small once, (-1, -1): %d told, last (%d, %d)",
        told,
        colour,
        trans);
    ToriRSServer_SendIfClosesub(player, slot);

    ToriRSServer_CaptureBegin(srv, &cap);
    ToriRSServer_SendRunClientscript(player, 2524, own, 2);
    ToriRSServer_SendIfOpensub(player, slot >> 16, slot & 0xffff, shop, 0);
    ToriRSServer_CaptureEnd(srv);
    told = mainmodal_selftest_shapes(srv, &cap, &colour, &trans);
    SELFTEST_CHECK(
        told == 1 && colour == 0 && trans == 150,
        "a screen's own shape is the only one told: %d told, last (%d, %d)",
        told,
        colour,
        trans);
    ToriRSServer_SendIfClosesub(player, slot);
}
