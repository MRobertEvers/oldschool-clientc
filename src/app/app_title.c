/*
 * The title screen: flames, captions, field lines, and the login handshake.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "app/app_internal.h"
#include "boot_telemetry.h"
#include "engine/title_panel.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The title frame every era centres on the canvas: the deob's titleX is
 * (canvasW - 765) / 2. Its braziers, and so the fire, sit at this frame's
 * edges whatever backdrop is drawn behind it. */
#define APP_TITLE_FRAME_W 765
/* How far past each edge of the frame the deob's braziers burn: it blends its
 * 128-column fire at titleX-22 and titleX+659 (765 - 128 + 22). */
#define APP_TITLE_FLAME_OUTSET 22

/* Private to this unit, declared up front so definition order is free. */
static void
app_login_set_client_identity(struct App* app);
static void
app_login_refresh_jag_checksums(struct App* app);
static void
app_login_refresh_archive_crcs(struct App* app);
static enum RS_TitleScreenPhase
app_title_phase(struct App const* app);
static enum RS_TitleLinkState
app_title_link_state(struct App const* app);
static void
app_title_resume_to_login(struct App* app);
static void
app_title_layout_accounts(struct App* app);

/*
 * The system-update line, or NULL when no update is pending.
 *
 * Reference drawScene: seconds = rebootTimer / 50 (fifty 20ms cycles to the
 * second), then minutes:seconds zero-padded. The 50 is spelled here as the
 * cycles-per-second it is, so the one place the client turns its own clock
 * into a wall-clock reading says which clock it means.
 *
 * The returned pointer is App-owned and lives until the next call, which is
 * the same frame lifetime the hovertext model has.
 */
char const*
app_reboot_timer_text(struct App* app)
{
    assert(app);
    return RS_SessionInfo_RebootTimerText(&app->session_info, APP_LOGIC_CYCLES_PER_SECOND);
}

/*
 * The blink period the title tree's focused input asks for, or 0 when nothing
 * on screen blinks.
 *
 * Read off the tree rather than kept on App because it is the widget's
 * property: two revisions may spell the caret differently and time it
 * differently, and both say so in their own INI.
 */
int
app_title_caret_blink(struct App const* app)
{
    assert(app);
    if( !app->tree )
        return 0;
    UITREE_SCAN_METER(app->tree);
    for( uint32_t i = 0; i < app->tree->component_count; i++ )
    {
        if( UITree_CompFreed(app->tree, i) || UITree_CompType(app->tree, i) != UIELEM_BUILTIN_LOGIN_INPUT )
            continue;
        if( UITree_LoginInput(app->tree, i)->field != app->title.focus )
            continue;
        return UITree_LoginInput(app->tree, i)->caret_blink;
    }
    return 0;
}

/*
 * Light the braziers, once the title tree's art is resident.
 *
 * The fire burns in front of two 128-wide columns of the backdrop, so it needs
 * the composited panel before it can start -- which is also why this is not
 * done at bake time: the sprite arrives through the same async asset pass
 * everything else does.
 *
 * A profile with no backdrop gets no fire rather than a fire over black. That
 * is the undeclared-means-absent contract again, and it is the honest answer:
 * the flames are a lighting effect on a picture, and without the picture they
 * are just two glowing rectangles.
 */
void
app_title_flames_start(struct App* app)
{
    struct ToriRS_Sprite* runes;
    struct ToriDraw_Sprite** panel_frames;
    struct ToriDraw_Sprite const* panel;
    uint32_t* column[TORIRS_FLAME_SIDES] = { NULL, NULL };
    uint32_t const* pair[TORIRS_FLAME_SIDES];
    int sprite_id;
    int scene_id;
    int frame_count = 0;
    int col_h;
    int frame_w;
    int frame_x;

    assert(app);
    if( app->flames || !app->provider || !app->scene )
        return;

    sprite_id = CacheProvider_SpriteIdByName(app->provider, "title_background");
    if( sprite_id < 0 )
        return;

    /*
     * Read the backdrop out of the SCENE, not the provider.
     *
     * Uploading a sprite hands its pixels to the scene and leaves the
     * provider's copy empty -- the client deliberately does not keep two of
     * every image. The scene is therefore where the picture actually is by the
     * time anything wants to look at it.
     */
    scene_id = UITreeSceneBridge_EnsureSprite(&app->bridge, sprite_id);
    if( scene_id < 0 )
        return;
    panel_frames = ToriDraw_SceneSpriteGet(app->scene, scene_id, &frame_count);
    if( !panel_frames || frame_count < 1 || !panel_frames[0] )
        return;
    panel = panel_frames[0];
    if( !panel->pixels_argb || panel->width < TORIRS_FLAME_W * 2 )
        return;

    /*
     * The column is taller than the heat field, and deliberately.
     *
     * The reference's surface is 128x265 while the fire it holds is
     * 128x256: the fire is drawn nine rows down, so its base lands in the
     * brazier bowl rather than at the bottom edge of the strip. Cutting the
     * column to the fire's own height instead leaves the flame standing on
     * the surface's edge, with a hard seam where the copied wall stops.
     */
    col_h = panel->height < TORIRS_FLAME_COLUMN_H ? panel->height : TORIRS_FLAME_COLUMN_H;

    /* The two strips the reference burns in. The deob blends its fire at
     * titleX-22 and titleX+659 whichever backdrop is under it, so that is
     * where the strips are cut -- when the backdrop has wall there.
     *
     * A wider backdrop (titlewide.png, 1089) is centred on the 765 frame and
     * does: its strips are cut 22 columns OUTSIDE each frame edge, and the
     * profile places the two components there with no lean (client_revconfig_osrs242_ui.ini).
     * Cut flush with the frame instead, the fire leant 22 columns out of its
     * own strip and lost them: on a canvas wider than 765 (a phone's 895) the
     * outer edge of each flame stopped dead in mid-air.
     *
     * title.jpg (765, osrs239 and older) has no wall past the frame, so its
     * strips stay hard against each edge and the profile keeps the lean; the
     * 22 columns it loses are off the 765 canvas anyway, as the deob's are. */
    frame_w = panel->width < APP_TITLE_FRAME_W ? panel->width : APP_TITLE_FRAME_W;
    frame_x = (panel->width - frame_w) / 2;
    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
    {
        int const outset = frame_x >= APP_TITLE_FLAME_OUTSET ? APP_TITLE_FLAME_OUTSET : 0;
        int src_x = side == TORIRS_FLAME_LEFT ? frame_x - outset
                                              : frame_x + frame_w - TORIRS_FLAME_W + outset;
        column[side] = ToriMem_Alloc(ToriMem_Process(), (size_t)TORIRS_FLAME_W * col_h * sizeof(*column[side]));
        assert(column[side]);
        for( int y = 0; y < col_h; y++ )
            memcpy(
                &column[side][(size_t)y * TORIRS_FLAME_W],
                &panel->pixels_argb[(size_t)y * panel->width + src_x],
                (size_t)TORIRS_FLAME_W * sizeof(*column[side]));
        pair[side] = column[side];
    }

    /* Runes are optional: without them the cooling map carries no glyphs and
     * the fire is a plain one, which is what a revision with no rune pack
     * honestly has. */
    sprite_id = CacheProvider_SpriteIdByName(app->provider, "runes");
    runes = sprite_id >= 0 ? CacheProvider_SpriteGet(app->provider, sprite_id) : NULL;

    app->flames = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*app->flames));
    assert(app->flames);
    TitleFlames_Init(app->flames, pair, TORIRS_FLAME_W, col_h, runes);

    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
        ToriMem_Free(ToriMem_Process(), column[side]);
}

void
app_title_flames_stop(struct App* app)
{
    assert(app);
    if( !app->flames )
        return;
    TitleFlames_Free(app->flames);
    ToriMem_Free(ToriMem_Process(), app->flames);
    app->flames = NULL;
}

/*
 * The title scene's `leave` for the fire (app/app_scene.c): the simulation,
 * and the two frames it last uploaded. Those sit under reserved scene ids that
 * no tree owns, so clearing the title tree does not touch them -- left alone
 * they were 2 x 135 KB of fire kept for the whole session.
 */
void
app_title_flames_release(struct App* app)
{
    static int const k_slot[TORIRS_FLAME_SIDES] = {
        UITREE_SCENE_TITLE_FLAME_LEFT_ID,
        UITREE_SCENE_TITLE_FLAME_RIGHT_ID,
    };

    assert(app);
    /* App_Init makes it, and a scene is only entered on an App it made. */
    assert(app->scene);
    app_title_flames_stop(app);
    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
        ToriDraw_SceneSpriteRemove(app->scene, k_slot[side]);
}

/*
 * A `group=title` sprite the client composed under an id of its own, which
 * nothing but the title's RevConfig can name.
 *
 * The same two branches Task_UIBuilderAssetsLoad takes for them: the backdrop
 * out of the BINARY table (dat2: the panel formats, at
 * CACHE_PROVIDER_SPRITE_TITLE_PANEL), and a jag lane's named member of an
 * archive (`format=` and `filename=`: titlebox, logo, runes, the backdrop's
 * jpeg_panel). Both are keyed by the section's name.
 *
 * What is NOT the title's alone is a dat2 `table=sprites` archive: it lands on
 * its real sprites-table id, and the gameframe's interfaces name ids too
 * (side_icons, options_radio_buttons) -- releasing one would make the game
 * read it back from the cache. Those stay; they are small beside the backdrop.
 */
static bool
app_title_art_is_own(struct UIBuilderSpriteReq const* req)
{
    assert(req);
    if( req->archive_id >= 0 )
        return false;
    if( strcmp(req->table, "binary") == 0 && req->archive[0] != '\0' &&
        (strcmp(req->format, TORIRS_TITLE_PANEL_FORMAT) == 0 ||
         strcmp(req->format, TORIRS_TITLE_WIDE_PANEL_FORMAT) == 0) )
        return true;
    return req->format[0] != '\0' && req->data_filename[0] != '\0';
}

/*
 * The title scene's `leave` for its art (app/app_scene.c).
 *
 * Which sprites are the title's is RevConfig's statement, not C's: the ones
 * whose section says `group=title`, the same tag that keeps them out of the
 * gameframe's bake. The profile is read again here for that list -- a few
 * hundred lines of local INI, once per login -- rather than remembered from
 * the title bake, so the answer cannot drift from what the next title bake
 * will load.
 *
 * Each is released from all three places that hold it: the toridraw scene
 * (its pixels: uploading moved them there), the bridge's id map, and the
 * provider's sprite and name tables. Gone from all three, the next title
 * bake's asset pass finds it not resident and decodes it again -- which is
 * what makes the title after a logout look exactly like the one at boot.
 *
 * Runs before the gameframe's bake clears the title tree, whose nodes still
 * hold the released scene ids; nothing draws in between (app_open_tree clears
 * the tree in the same call), and a renderer draws a missing id as nothing.
 */
void
app_title_art_release(struct App* app)
{
    struct UIBuilderManifest manifest;
    struct UIBuilderManifestSources src = { 0 };
    int released = 0;

    assert(app);
    assert(app->provider);

    src.ui_ini_path = app->cfg.revconfig_ui_ini;
    src.cache_ini_path = app->cfg.revconfig_cache_ini;
    src.inline_ini_path = app->cfg.revconfig_inline_ini;
    src.root_interface_id = -1;
    src.layout_group = APP_TITLE_LAYOUT_GROUP;
    uibuilder_manifest_init(&manifest);
    uibuilder_manifest_from_sources(&manifest, &src);

    for( int i = 0; i < manifest.sprite_count; i++ )
    {
        struct UIBuilderSpriteReq const* req = &manifest.sprites[i];
        int sprite_id;

        if( strcmp(req->group, APP_TITLE_LAYOUT_GROUP) != 0 || !app_title_art_is_own(req) )
            continue;
        /* Never loaded (a load that failed, a profile whose title never
         * baked): nothing is holding it. */
        sprite_id = CacheProvider_SpriteIdByName(app->provider, req->name);
        if( sprite_id < 0 )
            continue;
        UITreeSceneBridge_ReleaseSprite(&app->bridge, sprite_id);
        CacheProvider_SpriteRemove(app->provider, sprite_id);
        CacheProvider_SpriteNameMapRemove(app->provider, req->name);
        released++;
    }
    uibuilder_manifest_free(&manifest);
    TORIRS_LOG("scene: title art released (%d sprites)\n", released);
}

/* One frame of fire, uploaded into the two reserved scene slots. */
void
app_title_flames_tick(
    struct App* app,
    uint64_t now_ms)
{
    static int const k_slot[TORIRS_FLAME_SIDES] = {
        UITREE_SCENE_TITLE_FLAME_LEFT_ID,
        UITREE_SCENE_TITLE_FLAME_RIGHT_ID,
    };
    int elapsed;

    assert(app);
    if( !app->flames || !app->scene )
        return;

    elapsed = TitleFlames_ElapsedSince(app->flames, now_ms);
    if( !TitleFlames_Advance(app->flames, elapsed) )
        return;

    for( int side = 0; side < TORIRS_FLAME_SIDES; side++ )
    {
        size_t bytes = (size_t)app->flames->width * app->flames->height * sizeof(uint32_t);
        uint32_t* copy = TORIDRAW_MALLOC(bytes); /* Owned by the sprite */
        struct ToriDraw_Sprite* sprite;
        struct ToriDraw_Sprite** sprites;

        assert(copy);
        memcpy(copy, TitleFlames_Pixels(app->flames, (enum TitleFlameSide)side), bytes);
        sprite = ToriDraw_SpriteNewFromArgbOwned(copy, app->flames->width, app->flames->height);
        if( !sprite )
        {
            TORIDRAW_FREE(copy);
            continue;
        }
        sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
        assert(sprites);
        sprites[0] = sprite;
        /* Adding over a live id frees what was there and re-emits the load, so
         * the GPU lanes pick the new pixels up; the soft lane reads the scene
         * directly. */
        if( ToriDraw_SceneSpriteHas(app->scene, k_slot[side]) )
            ToriDraw_SceneSpriteRemove(app->scene, k_slot[side]);
        ToriDraw_SceneSpriteAdd(app->scene, k_slot[side], sprites, 1);
    }

    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * Show the group belonging to the current title screen, hide the rest.
 *
 * The title tree carries every screen at once -- menu, form, info, loading --
 * because they share a panel and rebuilding the tree per screen would flash
 * the whole backdrop. Which one is visible is the only thing that changes.
 *
 * Found by role, never by index: the tree is rebuilt whenever the window
 * changes shape, and a remembered index would then point at whatever landed in
 * that slot.
 */
void
app_title_sync_groups(struct App* app)
{
    static char const* const k_groups[] = {
        "title_menu_group",
        "title_form_group",
        "title_info_group",
        "title_accounts_group",
        "title_characters_group",
        "title_link_group",
        "title_progress_group",
    };
    /* Parallel to k_groups: which RS_TitleScreen each belongs to, and -1 for
     * the loading bar, which answers to the boot progress instead. */
    static int const k_screen[] = {
        RS_TITLE_MAIN_MENU,
        RS_TITLE_LOGIN_FORM,
        RS_TITLE_INFO,
        RS_TITLE_ACCOUNTS,
        RS_TITLE_CHARACTERS,
        RS_TITLE_LINK_PROMPT,
        -1,
    };
    int showing_progress;

    assert(app);
    if( !app->tree )
        return;

    /* First, because it can move the screen: once the device holds accounts
     * their cards are home, and the front menu is no longer where a player
     * lands. */
    app_title_layout_accounts(app);

    /* The bar owns the panel while there is one: the reference draws the
     * loading screen INSTEAD of the login box, in the same 360x200 space. */
    showing_progress = app->title.progress_percent >= 0;

    for( size_t i = 0; i < sizeof(k_groups) / sizeof(k_groups[0]); i++ )
    {
        int32_t idx = UITree_RoleNodeByName(app->tree, &app->ui_roles, k_groups[i]);
        int visible;

        if( idx < 0 )
            continue;
        visible = k_screen[i] < 0 ? showing_progress
                                  : (!showing_progress && k_screen[i] == (int)app->title.screen);
        UITree_SetScreenHiddenAt(app->tree, idx, !visible);
    }

    /* While a submitted login is dialling, the form stays up -- its message
     * lines are where "Connecting to server..." appears -- but the Login and
     * Cancel buttons are withdrawn: mid-handshake there is nothing either
     * could meaningfully do. The profile declares the role around exactly
     * the widgets it wants withdrawn; one that declares no such layer keeps
     * its buttons and loses nothing else. */
    {
        int32_t idx = UITree_RoleNodeByName(app->tree, &app->ui_roles, "title_form_buttons");
        if( idx >= 0 )
            UITree_SetScreenHiddenAt(app->tree, idx, RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_CONNECTING);
    }
}

/*
 * The Play Now cards, placed by how many there are.
 *
 * One card stands in the middle of the box; two stand where the front menu's
 * two buttons do; three or four make two rows, with a third card centred
 * under the first two. Cards past the count are hidden, and so is every one
 * on a world without the account server. The form's account icon shows only
 * when there is somewhere for it to go back to.
 *
 * Runs on a state change, never per frame: each role lookup here is a table
 * read, and nothing about the cards moves between changes.
 */
static void
app_title_layout_accounts(struct App* app)
{
    static int const k_column[2] = { 229, 389 };
    int const centre_x = 309;
    int shown;
    int32_t icon;
    int32_t chosen;

    assert(app);
    assert(app->tree);
    RS_TitleAccounts_BuildCards(&app->accounts);
    shown = RS_TitleAccounts_CardCount(&app->accounts);

    for( int i = 0; i < RS_TITLE_ACCOUNT_CARDS; i++ )
    {
        char role[48];
        int32_t card;
        int32_t name;
        int x;
        int y;

        snprintf(role, sizeof(role), "title_account_%d", i);
        card = UITree_RoleNodeByName(app->tree, &app->ui_roles, role);
        if( card < 0 )
            continue;
        UITree_SetScreenHiddenAt(app->tree, card, i >= shown);
        if( i >= shown )
            continue;
        if( shown == 1 )
        {
            x = centre_x;
            y = 236;
        }
        else if( shown == 2 )
        {
            x = k_column[i];
            y = 236;
        }
        else
        {
            x = shown == 3 && i == 2 ? centre_x : k_column[i % 2];
            y = i < 2 ? 205 : 267;
        }
        UITree_SetPositionAt(app->tree, card, x, y);
        snprintf(role, sizeof(role), "title_account_name_%d", i);
        name = UITree_RoleNodeByName(app->tree, &app->ui_roles, role);
        if( name >= 0 )
            UITree_SetTextAt(app->tree, name, RS_TitleAccounts_CardName(&app->accounts, i));
    }

    /* The accounts screen's one Play Now: the chosen account, or the first
     * -- the one signed in with last -- when the chosen one has gone. */
    if( app->title.chosen_account >= shown )
        app->title.chosen_account = 0;
    chosen = UITree_RoleNodeByName(app->tree, &app->ui_roles, "title_chosen_name");
    if( chosen >= 0 )
        UITree_SetTextAt(
            app->tree,
            chosen,
            shown > 0 ? RS_TitleAccounts_CardName(&app->accounts, app->title.chosen_account) : "");

    icon = UITree_RoleNodeByName(app->tree, &app->ui_roles, "title_form_accounts_icon");
    if( icon >= 0 )
        UITree_SetScreenHiddenAt(app->tree, icon, shown == 0);
    /* No cards left (a sign-out): the characters screen has nothing to show
     * and goes the way the accounts screen does. */
    if( shown == 0 && app->title.screen == RS_TITLE_CHARACTERS )
        RS_Title_SetScreen(&app->title, RS_TITLE_ACCOUNTS);
    RS_Title_SetHome(&app->title, shown > 0 ? RS_TITLE_ACCOUNTS : RS_TITLE_MAIN_MENU);
}

/* Write the device's accounts (FILE_WRITE; the page's IndexedDB on the
 * browser). Queued, never waited on: the list in memory is the truth. */
static void
app_accounts_save(struct App* app)
{
    assert(app);
    if( RS_TitleAccounts_Path(&app->accounts) )
        App_WorkLaterSave(app, CreateTask_AccountsSave(&app->accounts.device,
                                                     RS_TitleAccounts_Path(&app->accounts)));
}

/*
 * Start a sign-in at the account server: a device account's Play Now (`index`
 * is the account, whose refresh token is spent), a linked account's (`index`
 * into site.players, played on the site's session), or the credential form --
 * a password grant or a link -- (its two fields, the password cleared out of
 * the form as it is copied). The title shows "Connecting to server..." until
 * the task answers; app_title_tick waits.
 */
static void
app_accounts_begin_signin(
    struct App* app,
    enum RS_AccountSignInGrant grant,
    int index)
{
    char const* connecting = RS_LoginReplies_String(&app->title_profile.login_replies, "connecting");

    assert(app);
    RS_AccountSignIn_Begin(&app->accounts.signin, grant);
    if( grant == RS_ACCOUNT_SIGNIN_REFRESH )
    {
        assert(index >= 0);
        assert(index < app->accounts.device.count);
        snprintf(app->accounts.signin.username, sizeof(app->accounts.signin.username), "%s",
                 app->accounts.device.list[index].name);
        snprintf(app->accounts.signin.refresh_token, sizeof(app->accounts.signin.refresh_token),
                 "%s", app->accounts.device.list[index].refresh_token);
    }
    else if( grant == RS_ACCOUNT_SIGNIN_SITE )
    {
        assert(index >= 0);
        assert(index < app->accounts.site.count);
        snprintf(app->accounts.signin.username, sizeof(app->accounts.signin.username), "%s",
                 app->accounts.site.players[index]);
    }
    else
    {
        snprintf(app->accounts.signin.username, sizeof(app->accounts.signin.username), "%s",
                 RS_Title_FieldText(&app->title, RS_TITLE_FIELD_USERNAME));
        snprintf(app->accounts.signin.password, sizeof(app->accounts.signin.password), "%s",
                 RS_Title_FieldText(&app->title, RS_TITLE_FIELD_PASSWORD));
        RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_PASSWORD, NULL);
    }
    App_WorkLater(app, CreateTask_AccountSignIn(&app->accounts.signin));
    RS_Title_SetMessages(&app->title, connecting, NULL, NULL);
    RS_ClientPhase_LoginSubmitted(&app->phase);
    app_title_state_changed(app);
}

void
app_title_sign_out(struct App* app)
{
    assert(app);
    /* What the device saved goes: every refresh token it was keeping. */
    if( app->accounts.device.count > 0 )
    {
        while( app->accounts.device.count > 0 )
            RS_Accounts_Forget(&app->accounts.device, app->accounts.device.count - 1);
        app_accounts_save(app);
    }
    app->title.chosen_account = 0;
    /* A site login's linked accounts are its own cards: leaving them means
     * leaving the login, which the page does (and reloads past). */
    if( app->accounts.site.signed_in )
        app_session_site_sign_out();
    RS_Title_SetMessages(&app->title, NULL, NULL, NULL);
    app_title_state_changed(app);
}

/* Forget the device's own Play Now for `name`: the account is linked now, its
 * refresh tokens revoked, and its card is the site's. 1 when one was there. */
static int
app_accounts_forget_linked(
    struct App* app,
    char const* name)
{
    int index = RS_Accounts_Find(&app->accounts.device, name);

    if( index < 0 )
        return 0;
    RS_Accounts_Forget(&app->accounts.device, index);
    return 1;
}

/*
 * The sign-in answered. Good: a password or refresh grant's account goes first
 * in the device's list with its rotated refresh token, a link's joins the site
 * login's (and leaves the device's), and the game is dialled with the one-time
 * login -- from here the ordinary login result handling takes over. Refused:
 * back to the title with the server's words, and a refresh token the server
 * refused is forgotten, its account's name put in the form for a password --
 * unless the account is linked, whose card is the site's.
 */
static void
app_accounts_finish_signin(struct App* app)
{
    struct RS_AccountSignIn* signin = &app->accounts.signin;

    assert(app);
    assert(signin->done);
    if( signin->ok )
    {
        if( signin->grant == RS_ACCOUNT_SIGNIN_LINK )
        {
            RS_SiteSession_Add(&app->accounts.site, signin->name);
            if( app_accounts_forget_linked(app, signin->name) )
                app_accounts_save(app);
        }
        else if( signin->grant != RS_ACCOUNT_SIGNIN_SITE )
        {
            RS_Accounts_Remember(&app->accounts.device, signin->name, signin->new_refresh_token);
            app_accounts_save(app);
        }
        app_login_refresh_jag_checksums(app);
        app_login_refresh_archive_crcs(app);
        app_login_set_client_identity(app);
        ToriRS_Network_ConnectLoginToken(
            app->net, app->title_session.connect_target, signin->name, signin->otl);
        memset(signin, 0, sizeof(*signin));
        app_title_state_changed(app);
        return;
    }

    TORIRS_LOG("login: account server refused the sign-in: %s\n", signin->error);
    RS_ClientPhase_ShowTitle(&app->phase);
    if( signin->refresh_refused &&
        RS_SiteSession_Find(&app->accounts.site, signin->username) >= 0 )
    {
        /* Linked since this device saved it: the site's card plays it. */
        if( app_accounts_forget_linked(app, signin->username) )
            app_accounts_save(app);
        RS_Title_SetMessages(&app->title, signin->error, NULL, NULL);
    }
    else if( signin->refresh_refused )
    {
        int index = RS_Accounts_Find(&app->accounts.device, signin->username);

        if( index >= 0 )
        {
            RS_Accounts_Forget(&app->accounts.device, index);
            app_accounts_save(app);
        }
        RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_USERNAME, signin->username);
        RS_Title_SetScreen(&app->title, RS_TITLE_LOGIN_FORM);
        RS_Title_SetMessages(&app->title, "Your session has expired.",
                             "Please log in again.", NULL);
    }
    else
        RS_Title_SetMessages(&app->title, signin->error, NULL, NULL);
    memset(signin, 0, sizeof(*signin));
    app_title_state_changed(app);
}

/*
 * The title screen's state changed: redraw, and tell the retention gate.
 *
 * Both halves matter. Without the epoch bump the emit walk reuses last frame's
 * command buffer and the typed character never appears; without the redraw
 * request the frame loop may not present at all.
 */
void
app_title_state_changed(struct App* app)
{
    assert(app);
    app_title_sync_groups(app);
    UITree_HostInputsChanged(&app->ui_host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CLIENT_STATE));
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * The title music button.
 *
 * The reference's corner icon (`title_mute`, deob method1013) flips device
 * option 4 and restarts or stops "scape main"; class97 saves the flag with the
 * rest of preferences<N>.dat. Here the option store is the same flag and
 * RS_Prefs is the same file, written through the IO queue on every lane.
 *
 * "On" also asks that it be AUDIBLE, which the reference never had to: this
 * client boots with the master gain at zero (RS_CS2Host_OptionDefault), so an
 * enabled track on a fresh install is silent. A button that reads "on" over
 * silence is a lie, and one whose first click does nothing is broken, so
 * turning it on raises a zero master or music volume to full.
 */
bool
app_title_music_on(struct App const* app)
{
    assert(app);
    return RS_CS2Host_GetOption(
               &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED) == 0 &&
           RS_CS2Host_GetOption(
               &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) > 0 &&
           RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) >
               0;
}

void
app_title_music_toggle(struct App* app)
{
    assert(app);
    if( app_title_music_on(app) )
    {
        RS_CS2Host_SetOption(
            &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED, 1);
        return;
    }
    RS_CS2Host_SetOption(
        &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED, 0);
    if( RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME) <=
        0 )
        RS_CS2Host_SetOption(
            &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME, 100);
    if( RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME) <= 0 )
        RS_CS2Host_SetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, 100);
}

/*
 * Play the title's track while the title is up and the button allows it.
 *
 * The track is the profile's (the music button's song=), so nothing plays
 * until that button has been drawn once. Leaving the title does not stop it:
 * the reference lets "scape main" run into the world until the server's first
 * song replaces it, and a logout's StopAll silences it on the way back.
 */
static void
app_title_music_tick(struct App* app)
{
    /* The 2004 client's begins with the client, once: no button turns it off, and it
     * does not come back after a logout. */
    if( app->audio.old_music )
    {
        int const song = app->sound.title_music.playing ? -1 : app_old_music_title_song(app);

        app->sound.title_music.playing = true;
        if( song >= 0 )
            RS_Audio_TitleSong(&app->audio, song);
        return;
    }
    enum RS_TitleMusicStep step = RS_TitleMusic_Step(
        &app->sound.title_music,
        RS_ClientPhase_OnTitle(&app->phase),
        RS_CS2Host_GetOption(
            &app->host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED) != 0);

    if( step == RS_TITLE_MUSIC_PLAY )
        App_PlaySong(app, RS_TitleMusic_Song(&app->sound.title_music), true, 0, 0);
    else if( step == RS_TITLE_MUSIC_STOP )
        App_StopSong(app, 0);
}

/*
 * Publish a boot step to the title screen's loading bar.
 *
 * The percentage is the client's; the words are the profile's, looked up by
 * name. A revision that declares no such string gets the bar with no caption
 * rather than an English sentence it never chose.
 */
/*
 * Announce one step of the profile's preload list.
 *
 * The percentage and the words are both the step's, so a revision that
 * counts its boot differently -- and the two here do; one steps through
 * positions while the other sums weights -- says so in its profile rather
 * than in this function. A step the profile does not declare announces
 * nothing and the bar stays where it was, which is the same
 * undeclared-means-absent rule the rest of revconfig runs on.
 *
 * Returns the step so the caller can see whether it asked to be rendered.
 */
struct RS_PreloadStep const*
app_preload_announce(
    struct App* app,
    char const* step_name)
{
    struct RS_PreloadStep const* step = NULL;

    assert(app);
    assert(step_name);
    for( int i = 0; i < app->title_profile.preload.count; i++ )
    {
        if( strcmp(app->title_profile.preload.steps[i].name, step_name) == 0 )
        {
            step = &app->title_profile.preload.steps[i];
            break;
        }
    }
    if( !step )
        return NULL;

    if( step->percent >= 0 )
        RS_BootState_SetProgress(&app->boot, step->percent);
    RS_Title_SetProgress(
        &app->title,
        step->percent,
        step->say[0] ? RS_LoginReplies_String(&app->title_profile.login_replies, step->say) : NULL);
    if( RS_ClientPhase_OnTitle(&app->phase) )
        app_title_state_changed(app);
    return step;
}

void
app_title_progress(
    struct App* app,
    int percent,
    char const* string_key)
{
    assert(app);
    assert(string_key);
    RS_Title_SetProgress(
        &app->title, percent, RS_LoginReplies_String(&app->title_profile.login_replies, string_key));
    if( RS_ClientPhase_OnTitle(&app->phase) )
        app_title_state_changed(app);
}

/*
 * What the finished boot hands the screen over to.
 *
 * Normally the bar comes down: one left standing at 100 keeps the loading
 * group in front of whatever it was covering, which on a title bake is the
 * login form and after a login is the gameframe.
 *
 * Except on the boot a reloaded page makes. That client is not going to show a
 * login form at all -- it is going to ask for its session back -- and the bar
 * is the only thing on screen saying so. Clearing it here uncovers the form
 * for however many frames pass before the first logic tick arms the reconnect,
 * and the accumulator makes that a real number rather than a theoretical one:
 * a frame that pays out no 20 ms cycle runs no title tick at all. What the
 * player would see is an empty login box flashing up over a refresh they
 * asked for. So the bar stays where the boot left it and takes the
 * reconnect's own caption.
 */
void
app_title_boot_settled(struct App* app)
{
    assert(app);
    if( RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_TITLE && app->title_session.resume_pending )
    {
        /* 100, because the boot really did finish: everything this bar was
         * counting is loaded, and what is left is a handshake. */
        app_title_progress(app, 100, "reconnecting");
        return;
    }
    RS_Title_SetProgress(&app->title, -1, NULL);
}

/*
 * Give up on the resumed session and hand the screen to the player.
 *
 * Both ways out of a reconnect that will not happen come here: the server
 * saying it no longer has that session, and a client with nothing to dial it
 * with. Three things have to happen together, which is what makes it one
 * function rather than three lines at each site.
 *
 * The page's entry is DROPPED, because it names a session that is gone and a
 * second refresh would present the same retired key. The bar comes DOWN,
 * because it is the only thing on screen and it says "reconnecting". And the
 * form comes up EMPTY -- not because the fields are worth clearing, but
 * because they were never filled: the page handed this boot a name and a key
 * and no password, and a login is now the player's to perform.
 *
 * On an account-server world that login is not a form at all: the account
 * plays from a Play Now card, and a linked one's password is refused
 * everywhere (torirs_server_auth.h "Linked player accounts"). The form there
 * asked a linked player for a password they do not have on every reload of
 * a phone tab (2026-11-16). So the screen goes to the title's home -- the cards once the
 * site session and the device's file are read (RS_Title_SetHome moves it
 * along if they land later) -- and the player taps Play Now, which is still
 * their login to perform: nothing signs in on its own.
 */
static void
app_title_resume_to_login(struct App* app)
{
    assert(app);
    app_session_resume_forget();
    RS_TitleSession_ResumeRefused(&app->title_session);
    RS_Title_SetProgress(&app->title, -1, NULL);
    RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_USERNAME, "");
    RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_PASSWORD, "");
    if( RS_TitleAccounts_OAuth(&app->accounts) )
    {
        RS_Title_SetScreen(&app->title, app->title.home);
        RS_Title_SetMessages(
            &app->title,
            RS_LoginReplies_String(&app->title_profile.login_replies, "session_expired"),
            RS_LoginReplies_String(&app->title_profile.login_replies, "choose_account"),
            NULL);
        RS_ClientPhase_ShowTitle(&app->phase);
        app_title_state_changed(app);
        return;
    }
    /* After the fields, so the caret starts in the username rather than in the
     * password a prefilled name would have sent it to. */
    RS_Title_SetScreen(&app->title, RS_TITLE_LOGIN_FORM);
    /* What happened, then what to do about it -- and both are the profile's
     * words. A revision that declares neither shows a bare form, which is
     * still the right screen. */
    RS_Title_SetMessages(
        &app->title,
        RS_LoginReplies_String(&app->title_profile.login_replies, "session_expired"),
        RS_LoginReplies_String(&app->title_profile.login_replies, "enter_credentials"),
        NULL);
    RS_ClientPhase_ShowTitle(&app->phase);
    app_title_state_changed(app);
}

/*
 * Compose one credential line: prefix, the value (masked if the widget asked),
 * and the caret when this field has focus and the blink is showing.
 *
 * The host composes it rather than the widget because the pieces belong to
 * different owners -- the value and the focus are the model's, the blink is the
 * client's clock, and the spelling of the prefix, the mask and the caret are
 * the revision's. The reference draws exactly this, as one string, because
 * centring or measuring the label separately from the value would not
 * reproduce it (Client-TS titleScreenDraw, deob method8166).
 *
 * The returned pointer is App-owned and lives until the next call: the same
 * frame lifetime the hovertext and reboot-timer strings have.
 */
int
app_title_field_line(
    struct App* app,
    struct UITreeHostRequest* req)
{
    struct UITreeLoginInputConfig const* cfg = req->u.get_title_field.config;
    char const* value;
    char masked[RS_TITLE_FIELD_LEN];
    int focused;
    int caret_showing = 0;

    assert(app);
    assert(cfg);

    if( !RS_ClientPhase_OnTitle(&app->phase) )
        return 0;
    if( cfg->field < 0 || cfg->field >= RS_TITLE_FIELD_COUNT )
        return 0;

    value = RS_Title_FieldText(&app->title, (enum RS_TitleField)cfg->field);
    if( cfg->mask[0] != '\0' )
    {
        size_t len = strlen(value);
        if( len >= sizeof(masked) )
            len = sizeof(masked) - 1;
        memset(masked, cfg->mask[0], len);
        masked[len] = '\0';
        value = masked;
    }

    focused = app->title.focus == cfg->field;
    /* caret_blink=0 is a SOLID caret, not an absent one -- the header's
     * "default 0 = never blink" (revconfig.h) means always shown. A profile
     * that wants no caret at all declares caret= empty instead. */
    if( focused )
        caret_showing = cfg->caret_blink > 0
                            ? (int)(FrameClockSerial_LogicCycle(&app->frame_clock.serial) %
                                    (uint64_t)cfg->caret_blink) < cfg->caret_blink / 2
                            : 1;

    snprintf(
        app->title_session.field_line[cfg->field],
        sizeof(app->title_session.field_line[cfg->field]),
        "%s%s%s",
        cfg->prefix,
        value,
        caret_showing ? cfg->caret : "");

    if( req->u.get_title_field.out_focused )
        *req->u.get_title_field.out_focused = focused;
    *req->u.get_title_field.out_text = app->title_session.field_line[cfg->field];
    return 1;
}

/*
 * Submit whatever is in the login form.
 *
 * The one path a clicked Login, an Enter on the password and an autologin all
 * take, which is what makes the scripted lanes exercise the login screen
 * instead of going around it.
 */
/*
 * Restate the login checksums from the cache server, when that is where they
 * came from at boot.
 *
 * Before EVERY dial, because the init-time read alone left a trap: the server
 * repacks whenever its content changes, and a client that had been sitting at
 * the title since before the repack sent boot-time sums with each attempt --
 * a reply=6 ("client out of date") loop that no retry could leave, on
 * exactly the machine that keeps a client open across server iterations.
 * One HTTP GET per Login click; a failed read keeps the table it has.
 */
/* The login block carries the same identity the cache scripts are told
 * (RS_CS2Host.vms, resolved in App_Init): a mobile client says so
 * on the wire, and the server opens the mobile gameframe for it. */
static void
app_login_set_client_identity(struct App* app)
{
    assert(app);
    assert(app->net);
    app->net->client_type = app->host.vms->client_type;
    /* [lowmem] login_flag: the block says whether the low-memory mode is on. */
    app->net->lowmem = app->lowmem.login_flag;
    /* LoginPlatformType: 2 ANDROID, 3 APPLE (the iOS client, 8). */
    app->net->platform_type = !app->host.vms->on_mobile           ? 0
                              : app->host.vms->client_type == 8 ? 3
                                                         : 2;
}

static void
app_login_refresh_jag_checksums(struct App* app)
{
#if !defined(TORIRS_PLATFORM_WEB)
    int32_t crc[9];

    assert(app);
    if( !CacheMounts_JagCrcFromOnDemand(&app->cache_mounts) || !app->net || !app->net->rev )
        return;
    if( PlatformXIO_Dat1OnDemandJagChecksumsRefresh(app->load_queue.px, crc) == 0 )
        GameProtoRev_SetJagChecksums(app->net->rev, crc);
#else
    (void)app;
#endif
}

/* The OSRS login block's CRC slots: the CRC of each reference table of the
 * cache this client runs from (login_osrs_block.h), so a world that checks
 * them (its server revconfig's [login] check_crcs) can tell a client whose
 * cache is not the one it serves. Read at every login, so a JS5 client
 * states what it has synced by then. The desktop builds them from its dat2
 * disk's reference tables; the browser from the reference-table containers
 * its executor reads (IndexedDB or JS5), gathered once the cache is known.
 * A client with no dat2 cache (a dat1 cache), or a browser whose gather has
 * not finished, states none and sends the block's old values. */
static void
app_login_refresh_archive_crcs(struct App* app)
{
    uint32_t crc[TORIRS_NET_ARCHIVE_CRC_MAX];
    int count = 0;

    assert(app);
    assert(app->net);
#if defined(TORIRS_PLATFORM_WEB)
    count = PlatformWeb_IO_ArchiveCrcs(app->load_queue.px, crc, TORIRS_NET_ARCHIVE_CRC_MAX);
#else
    if( PlatformX_IO_HasDat2Disk(app->load_queue.px) )
        count = PlatformX_IO_ArchiveCrcs(app->load_queue.px, crc, TORIRS_NET_ARCHIVE_CRC_MAX);
#endif
    ToriRS_Network_SetArchiveCrcs(app->net, crc, count);
}

/* The session machine works in phases and link states rather than in this
 * client's screens and socket states, because the rules it owns are the same
 * whether the screen is a cache-built title or a headless boot. These two say
 * which is which. */
static enum RS_TitleScreenPhase
app_title_phase(struct App const* app)
{
    assert(app);
    switch( RS_ClientPhase_Screen(&app->phase) )
    {
    case APP_SCREEN_TITLE: return RS_TITLE_PHASE_TITLE;
    case APP_SCREEN_CONNECTING: return RS_TITLE_PHASE_CONNECTING;
    case APP_SCREEN_GAME: return RS_TITLE_PHASE_GAME;
    default: return RS_TITLE_PHASE_OTHER;
    }
}

static enum RS_TitleLinkState
app_title_link_state(struct App const* app)
{
    assert(app);
    if( !app->net )
        return RS_TITLE_LINK_ABSENT;
    if( app->net->state == TORIRS_NET_GAME )
        return RS_TITLE_LINK_IN_GAME;
    if( app->net->state == TORIRS_NET_DISCONNECTED )
        return RS_TITLE_LINK_DOWN;
    return RS_TITLE_LINK_BUSY;
}

void
app_title_submit(struct App* app)
{
    char const* user;

    assert(app);
    app->title.submit_requested = 0;
    ToriRS_BootTelemetry_Mark("login_submit");

    /* On an account-server world the form is a password grant, not a password
     * on the wire: the dial waits for the one-time login it buys. */
    if( RS_TitleAccounts_OAuth(&app->accounts) )
    {
        char const* name = RS_Title_FieldText(&app->title, RS_TITLE_FIELD_USERNAME);
        int linked;

        if( !App_NetEnabled(app) || !name[0] ||
            RS_AccountSignIn_Busy(&app->accounts.signin) )
            return;
        if( !app->accounts.site.signed_in )
        {
            app_accounts_begin_signin(app, RS_ACCOUNT_SIGNIN_PASSWORD, -1);
            return;
        }
        /* Already linked to this site login: its password no longer signs
         * it in, and the session does -- so the session plays it. */
        linked = RS_SiteSession_Find(&app->accounts.site, name);
        if( linked >= 0 )
        {
            RS_Title_SetFieldText(&app->title, RS_TITLE_FIELD_PASSWORD, NULL);
            app_accounts_begin_signin(app, RS_ACCOUNT_SIGNIN_SITE, linked);
            return;
        }
        /* Signed in to a site login: link this account to it, or just log
         * in. The form keeps both fields behind the prompt for either. */
        {
            char line[RS_TITLE_MESSAGE_LEN];

            snprintf(line, sizeof(line), "Link %s to %s?", name, app->accounts.site.user);
            RS_Title_SetMessages(&app->title, line,
                                 "A linked account signs in only from this site login.",
                                 "Log in signs in with the password, unlinked.");
        }
        app->title.link_choice = RS_TITLE_LINK_NONE;
        RS_Title_SetScreen(&app->title, RS_TITLE_LINK_PROMPT);
        app_title_state_changed(app);
        return;
    }

    /* The password is not read here: the connect happens a tick later and
     * takes both straight off the form -- see RS_TitleSession. */
    user = RS_Title_FieldText(&app->title, RS_TITLE_FIELD_USERNAME);
    if( !RS_TitleSession_Submit(
            &app->title_session, App_NetEnabled(app), user[0] != '\0') )
        return;

    /* The client knows WHEN to say this; the revision says what. */
    RS_Title_SetMessages(
        &app->title, NULL, RS_LoginReplies_String(&app->title_profile.login_replies, "connecting"), NULL);
    RS_ClientPhase_LoginSubmitted(&app->phase);
    app_title_state_changed(app);
    /*
     * And stop here, one frame short of dialling.
     *
     * Everything above is a change to what is ON SCREEN -- the message line,
     * and the Login/Cancel buttons that app_title_sync_groups withdraws for
     * APP_SCREEN_CONNECTING -- and none of it has been drawn yet.
     * app_title_state_changed has asked for the frame; connecting here would
     * spend the rest of this tick, and every tick after it, on a handshake and
     * then on the whole gameframe's assets, with the pre-click picture still on
     * the screen. The player clicks Login and watches nothing happen.
     *
     * The tick ends instead, the frame goes out, and app_title_tick dials on
     * the next one -- RS_TitleSession_Submit has already armed that.
     */
}

/*
 * The title screen's own tick: autologin, submit, and the login result.
 *
 * Runs while the session is on the title screen or connecting through it. The
 * frame loop keeps drawing throughout, which is where "Connecting to
 * server..." appears -- the reference does the same, and it is the reason the
 * connect had to come out of App_Init.
 */
int
app_title_tick(struct App* app)
{
    int redraw = 0;

    assert(app);
    app_title_music_tick(app);

    /*
     * A networked profile that declares no title screen still has to log in.
     *
     * Any manifest whose revconfig predates [layout:title] is in that
     * position: it boots straight to the gameframe, so there is no screen to
     * show progress on -- but the credentials still have to reach the server,
     * so this path submits for it (App_Init does not dial).
     */
    if( RS_TitleSession_TakeHeadlessLogin(
            &app->title_session, App_NetEnabled(app), app_title_phase(app)) )
    {
        app_login_refresh_jag_checksums(app);
        app_login_refresh_archive_crcs(app);
        app_login_set_client_identity(app);
        ToriRS_Network_ConnectLogin(
            app->net,
            app->title_session.connect_target,
            app->title_session.user,
            app->title_session.password);
        return 0;
    }

    if( !RS_ClientPhase_OnTitle(&app->phase) )
        return 0;
    /* Nothing to submit into until the title tree is up. */
    if( !RS_ClientPhase_Ready(&app->phase) )
        return 0;

    /* The device's saved accounts, read once. The title is the plain front
     * menu until they land, then their cards (app_title_layout_accounts). */
    if( RS_TitleAccounts_TakeDeviceLoad(&app->accounts) )
        App_WorkLater(
            app, CreateTask_AccountsLoad(&app->accounts.device,
                                    RS_TitleAccounts_Path(&app->accounts),
                                    RS_AccountsLoad_DoneFlag(&app->accounts.device_load)));
    if( RS_AccountsLoad_TakeShow(&app->accounts.device_load) )
    {
        app_title_state_changed(app);
        redraw = 1;
    }
    /* The site session, asked once. Its linked accounts become cards, and
     * the device's own Play Now for any of them is dropped: linking revoked
     * its token. Waits for the device's file, which it edits. */
    if( RS_TitleAccounts_TakeSiteLoad(&app->accounts) )
        App_WorkLater(
            app, CreateTask_SiteSessionLoad(&app->accounts.site,
                                       RS_AccountsLoad_DoneFlag(&app->accounts.site_load)));
    if( RS_AccountsLoad_TakeShow(&app->accounts.site_load) )
    {
        int forgot = 0;

        for( int i = 0; i < app->accounts.site.count; i++ )
            forgot |= app_accounts_forget_linked(app, app->accounts.site.players[i]);
        if( forgot )
            app_accounts_save(app);
        app_title_state_changed(app);
        redraw = 1;
    }

    /*
     * A sign-in at the account server is in flight. Nothing else on the
     * title moves until it answers -- above all not the login-failed check
     * below, which reads an undialled link as a refusal.
     */
    if( RS_AccountSignIn_Busy(&app->accounts.signin) )
    {
        if( !RS_AccountSignIn_TakeAnswer(&app->accounts.signin) )
            return redraw;
        app_accounts_finish_signin(app);
        return 1;
    }
    if( app->title.play_requested >= 0 )
    {
        int card = app->title.play_requested;

        app->title.play_requested = -1;
        if( RS_TitleAccounts_OAuth(&app->accounts) &&
            card < RS_TitleAccounts_CardCount(&app->accounts) && App_NetEnabled(app) )
            app_accounts_begin_signin(app,
                                      RS_TitleAccounts_CardGrant(&app->accounts, card),
                                      RS_TitleAccounts_CardIndex(&app->accounts, card));
        return 1;
    }
    /* The link prompt was answered: back on the form, whose fields it kept,
     * where "Connecting..." and any refusal are shown. */
    if( app->title.link_choice != RS_TITLE_LINK_NONE )
    {
        enum RS_TitleLinkChoice choice = app->title.link_choice;

        app->title.link_choice = RS_TITLE_LINK_NONE;
        RS_Title_SetScreen(&app->title, RS_TITLE_LOGIN_FORM);
        if( RS_TitleAccounts_OAuth(&app->accounts) && App_NetEnabled(app) )
            app_accounts_begin_signin(app,
                                      choice == RS_TITLE_LINK_LINK ? RS_ACCOUNT_SIGNIN_LINK
                                                                   : RS_ACCOUNT_SIGNIN_PASSWORD,
                                      -1);
        else
            app_title_state_changed(app);
        return 1;
    }

    /*
     * A reloaded page, asking for the session it was already in.
     *
     * Ahead of the prefill because it replaces it. The page hands a reload a
     * name and a resume token, and the name is NOT typed into the form: the
     * player refreshed a tab, and what they are owed is the world back, not a
     * login screen with their own account already filled into it. Nothing is
     * shown of the form at all -- the bar app_title_boot_settled left standing
     * covers it and says "reconnecting" -- and the dial that arms here reads
     * the session rather than the two empty boxes behind that bar.
     */
    if( RS_TitleSession_TakeResume(
            &app->title_session, RS_ClientPhase_Ready(&app->phase), app_title_phase(app)) )
    {
        ToriRS_BootTelemetry_Mark("resume_submit");
        if( RS_TitleSession_Submit(&app->title_session, App_NetEnabled(app), true) )
        {
            RS_ClientPhase_LoginSubmitted(&app->phase);
            app_title_state_changed(app);
        }
        else
        {
            /* Nothing to dial it through. Left alone, the bar would say
             * "reconnecting" until the player closed the tab. */
            TORIRS_ERR("login: a resumed session has no link to reconnect through\n");
            app_title_resume_to_login(app);
        }
        return 1;
    }

    /* Credentials from the command line or the manifest: prefill and submit
     * once. */
    if( RS_TitleSession_TakePrefill(
            &app->title_session, RS_ClientPhase_Ready(&app->phase), app_title_phase(app)) )
    {
        RS_Title_SetFieldText(
            &app->title, RS_TITLE_FIELD_USERNAME, app->title_session.user);
        RS_Title_SetFieldText(
            &app->title, RS_TITLE_FIELD_PASSWORD, app->title_session.password);
        RS_Title_SetScreen(&app->title, RS_TITLE_LOGIN_FORM);
        app->title.submit_requested = 1;
        redraw = 1;
    }

    if( app->title.submit_requested )
    {
        app_title_submit(app);
        redraw = 1;
        /* A sign-in at the account server started: the link is not dialled
         * yet, and the login-failed check below would read that as a refusal. */
        if( RS_AccountSignIn_Busy(&app->accounts.signin) )
            return redraw;
    }
    /*
     * The connect the previous tick deferred, now that its frame has been
     * drawn. Read out of the form rather than carried across, because the form
     * IS the state -- nothing can have edited it in between, and a copy would
     * be a second place for the credentials to live.
     */
    else if( RS_TitleSession_TakePendingConnect(&app->title_session) )
    {
        /* Except a reconnect, which has no form to read: nothing was typed
         * into one and the boxes behind the bar are empty. It dials the name
         * the page handed back, and GAMERECONNECT presents the session's key
         * where a login would put the password. */
        bool const resumed = app->title_session.resume_dial;

        app_login_refresh_jag_checksums(app);
        app_login_refresh_archive_crcs(app);
        app_login_set_client_identity(app);
        ToriRS_Network_ConnectLogin(
            app->net,
            app->title_session.connect_target,
            resumed ? app->title_session.user
                    : RS_Title_FieldText(&app->title, RS_TITLE_FIELD_USERNAME),
            resumed ? app->title_session.password
                    : RS_Title_FieldText(&app->title, RS_TITLE_FIELD_PASSWORD));
        redraw = 1;
    }

    /* The handshake finished: the server's IF_OPENTOP roots the gameframe. */
    if( RS_TitleSession_LoginSucceeded(app_title_phase(app), app_title_link_state(app)) )
    {
        ToriRS_BootTelemetry_Mark("login_ok");
        /* A logout's cancelled tasks have all exited by the next login. */
        App_PendingTrace(app, "at login");
        /* TORIRS_MEM_DUMP_AT_LOGIN=1: ToriMem's group tree at every login,
         * after the last session is torn down -- what a relog leaves behind,
         * session by session (a leak audit over many relogs). */
        {
            static int dump = -1;

            if( dump < 0 )
                dump = getenv("TORIRS_MEM_DUMP_AT_LOGIN") != NULL;
            if( dump )
                ToriMem_DumpTree(stderr);
        }
        /*
         * The one moment these credentials are known to work.
         *
         * A browser tab that is reloaded loses the heap and the socket with
         * it; handing the page this session's resume token and what it was
         * dialled with is what lets the next boot ask for the same session
         * back instead of opening on an empty form. Taken from the network
         * rather than from the form because that is what was actually sent --
         * the same pair the in-process reconnect redials with. Native lanes
         * keep the record and have nothing to hand it to.
         * @see app_session_resume.c.
         */
        app_session_resume_remember_net(app->net);
        App_OpenRootInterface(app, -1);
        return 1;
    }

    /*
     * The handshake failed. Back to the form, with what the server said.
     *
     * The reply code is the only thing separating "wrong password" from "this
     * world is full" from "you have only just left another world", and the
     * player is owed the difference. The words are the profile's; if it
     * declares none, the code goes to the log and the screen says nothing
     * rather than inventing a sentence.
     *
     * Not while the dial is still queued. app_title_submit puts the screen on
     * APP_SCREEN_CONNECTING one tick BEFORE it connects (RS_TitleSession),
     * and TORIRS_NET_DISCONNECTED is also the state a network that has never
     * been dialled sits in -- so without this the submit tick reads its own
     * not-yet-started handshake as a failure, and the player is shown
     * [login_reply:default] ("Unexpected server response") on the way to a
     * login that then succeeds.
     */
    if( RS_TitleSession_LoginFailed(
            &app->title_session, app_title_phase(app), app_title_link_state(app)) )
    {
        struct RS_LoginReply const* reply;

        /*
         * A reloaded page's GAMERECONNECT was refused: the session it named has
         * gone (logged out, saved, its slot reused, or older than the server
         * keeps one).
         *
         * This is where the reload stops being special. There is no password
         * kept anywhere to log in with -- deliberately, see
         * app_session_resume.c -- so the client stops pretending the refresh
         * is still in progress and hands the screen to the player. The reply
         * code is not shown: it is an answer about a session the player never
         * asked about, and "invalid username or password" over an empty form
         * would be a lie about the one they are about to type.
         */
        if( ToriRS_Network_TakeResumeRefused(app->net) )
        {
            TORIRS_LOG("login: the resumed session was not handed back; back to the form\n");
            app_title_resume_to_login(app);
            return 1;
        }
        reply = RS_LoginReplies_Get(&app->title_profile.login_replies, app->net->login_reply);

        RS_ClientPhase_ShowTitle(&app->phase);
        if( reply )
        {
            RS_Title_SetMessages(&app->title, reply->line[0], reply->line[1], reply->line[2]);
            if( reply->screen >= 0 )
                RS_Title_SetScreen(&app->title, (enum RS_TitleScreen)reply->screen);
        }
        else
        {
            TORIRS_ERR(
                "login: rejected with reply=%d and the profile declares no text for it\n",
                app->net->login_reply);
            RS_Title_SetMessages(&app->title, NULL, NULL, NULL);
        }
        app_title_state_changed(app);
        return 1;
    }

    return redraw;
}

/*
 * The login form, for the browser's password manager (platform_credential_form.h).
 *
 * The credential form is "showing" only while it is the screen and its two
 * fields are on the tree: the inputs the page lays over them are only ever
 * where a field is drawn. The boxes are the fields' drawn bounds, the same
 * rectangles a click on the canvas hits.
 */
int
App_TakeCredentialForm(
    struct App* app,
    struct PlatformCredentialForm* out)
{
    static char const* const k_roles[2] = { "login_username", "login_password" };
    struct PlatformCredentialForm now;

    assert(app);
    assert(out);
    memset(&now, 0, sizeof(now));
    now.connecting = RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_CONNECTING;
    now.in_game = RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_GAME;
    now.showing = app->tree && RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_TITLE &&
                  app->title.screen == RS_TITLE_LOGIN_FORM && app->title.progress_percent < 0;
    for( int i = 0; i < 2 && now.showing; i++ )
    {
        int32_t node = UITree_RoleNodeByName(app->tree, &app->ui_roles, k_roles[i]);
        struct ToriDraw_Font* font;

        if( node < 0 ||
            !UITree_NodeDrawnBounds(app->tree, node, &now.x[i], &now.y[i], &now.w[i], &now.h[i]) )
        {
            now.showing = 0;
            continue;
        }
        /* A login_input's row y is the text's BASELINE (the deob's
         * drawString(s, x, y); uitree_emit.c), so the line it draws starts one
         * ascent above it and is as tall as the font's line box. That line,
         * not the node's box below it, is where the input has to be. */
        font = ToriDraw_SceneFontGet(app->scene,
                                     UITree_LoginInput(app->tree, node)->font_id);
        if( font )
        {
            now.y[i] -= font->line_height;
            now.h[i] = ToriDraw_FontLineBoxHeight(font);
        }
    }
    now.focus = app->title.focus;
    now.password_len = (int)strlen(RS_Title_FieldText(&app->title, RS_TITLE_FIELD_PASSWORD));
    snprintf(now.username, sizeof(now.username), "%s",
             RS_Title_FieldText(&app->title, RS_TITLE_FIELD_USERNAME));
    /* Both zeroed whole, so the padding compares too. */
    if( !RS_Title_TakeCredentialForm(&app->title, &now) )
        return 0;
    *out = now;
    return 1;
}

/* The page's form is only ever over the credential form; anything it says
 * once that screen has gone is a message that crossed a screen change. */
static int
app_credential_form_live(struct App const* app)
{
    return RS_ClientPhase_Screen(&app->phase) == APP_SCREEN_TITLE && app->title.screen == RS_TITLE_LOGIN_FORM;
}

void
App_CredentialInput(
    struct App* app,
    int field,
    char const* text)
{
    assert(app);
    assert(field == RS_TITLE_FIELD_USERNAME || field == RS_TITLE_FIELD_PASSWORD);
    assert(text);
    if( !app_credential_form_live(app) )
        return;
    if( strcmp(RS_Title_FieldText(&app->title, (enum RS_TitleField)field), text) == 0 )
        return;
    RS_Title_SetFieldText(&app->title, (enum RS_TitleField)field, text);
    app_title_state_changed(app);
}

void
App_CredentialFocus(
    struct App* app,
    int field)
{
    assert(app);
    assert(field == RS_TITLE_FIELD_USERNAME || field == RS_TITLE_FIELD_PASSWORD);
    if( !app_credential_form_live(app) || app->title.focus == field )
        return;
    app->title.focus = field;
    app_title_state_changed(app);
}

void
App_CredentialSubmit(struct App* app)
{
    assert(app);
    if( !app_credential_form_live(app) )
        return;
    app->title.submit_requested = 1;
    app_title_state_changed(app);
}
