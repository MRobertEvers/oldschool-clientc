/*
 * Contract test for the runtime interface-slot API (RS_UISlots open/close and
 * SetTab) against a real dat1 cache + rs245_2lc RevConfig build — the surface
 * the network exec layer drives when IF_OPENMAIN/IF_OPENSIDE/IF_SETTAB arrive.
 */
#include "app.h"
#include "game/rs_if1_buttons.h"
#include "game/rs_ui_slots.h"
#include "revconfig/revconfig.h"
#include "rscache_profile.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"
#include "varp/varp_manager.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#define TEST_CHECK(cond)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);                     \
            abort();                                                                               \
        }                                                                                          \
    } while( 0 )

static int
node_child_count(
    struct UITree const* tree,
    int32_t idx)
{
    int count = 0;
    if( idx < 0 )
        return -1;
    for( int32_t child = UITree_CompFirstChild(tree, idx); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
        count++;
    return count;
}

int
main(
    int argc,
    char** argv)
{
    struct App app;
    struct AppConfig cfg = { 0 };
    /* The host's game clock (clock/game_clock.h): every App needs one. */
    static struct GameClock clock;
    GameClock_Init(&clock);
    cfg.game_clock = &clock;

    cfg.cache_dir = argc > 1 ? argv[1] : "../cache254";
    cfg.cache_kind = APP_CACHE_DAT1;
    /*
     * The four identity fields a manifest's [cache:boot] states.
     *
     * `app_provider_set_cache_profile` asserts they were stated, because a
     * memset-zeroed profile is an UNIDENTIFIED cache and the decoders would
     * otherwise guess an era from the container, which a dat1 cache does not
     * determine. This test builds its AppConfig by hand and so has to say them
     * itself; they are `manifests/manifest_rs254lc.ini`'s, for the same cache
     * this test's default argument names.
     */
    cfg.cache_game = RSCACHE_GAME_RS2;
    cfg.cache_epoch = RSCACHE_EPOCH_DAT1;
    cfg.cache_revision = 254;
    cfg.cache_quirks = RSCACHE_QUIRK_NONE;
    cfg.cache_identity_set = 1;
    cfg.config_dir = "../config";
    cfg.script_dir = "../script";
    cfg.viewer.interface_id = 84;
    cfg.revconfig_ui_ini =
        argc > 2 ? argv[2] : "../revconfig/rs245_2lc/client_revconfig_rs245_2lc_ui.ini";
    cfg.revconfig_cache_ini =
        argc > 3 ? argv[3] : "../revconfig/rs245_2lc/client_revconfig_rs245_2lc.ini";

    App_Init(&app, &cfg);
    App_OpenRootInterface(&app, cfg.viewer.interface_id);
    App_BootWait(&app);

    /* Seeding from the INI: boot tab is 3 (selected=), tab slots carry their
     * componentno defaults, tab 7 is empty, and the slot= mount regions exist. */
    assert(app.slots.side_tab == 3);
    assert(RS_UISlots_TabEnabled(&app.slots, 3));
    assert(!RS_UISlots_TabEnabled(&app.slots, 7));
    assert(app.slots.main_modal_index >= 0);
    assert(app.slots.side_modal_index >= 0);
    assert(app.slots.chat_index >= 0);
    assert(app.slots.main_modal_id == -1 && app.slots.side_modal_id == -1);
    printf("PASS: slots seeded from tree (tab=%d)\n", app.slots.side_tab);

    /* IF_OPENMAIN: bank-style modal mounts a pack under the viewport region. */
    RS_UISlots_OpenMain(&app, 12);
    App_BootWait(&app);
    assert(app.slots.main_modal_id == 12);
    assert(node_child_count(app.tree, app.slots.main_modal_index) > 0);
    printf(
        "PASS: OpenMain(12) mounted %d children\n",
        node_child_count(app.tree, app.slots.main_modal_index));

    /* IF_CLOSE: modal cleared, mount region childless again. */
    RS_UISlots_CloseModal(&app);
    App_BootWait(&app);
    assert(app.slots.main_modal_id == -1);
    assert(node_child_count(app.tree, app.slots.main_modal_index) == 0);
    printf("PASS: CloseModal cleared the mount\n");

    /* U5: a queued slot mount names its slot, not the node index it had when
     * it was queued. A tree rebuilt in between (RS_UISlots_RebindTree) can
     * leave the old index naming another node or none; the mount re-resolves
     * the slot when it runs, and a slot this tree no longer has is skipped. */
    {
        int32_t const region = app.slots.main_modal_index;
        RS_UISlots_OpenMain(&app, 12);
        app.slots.main_modal_index = -1; /* the rebuilt tree has no main region */
        App_BootWait(&app);
        TEST_CHECK(node_child_count(app.tree, region) == 0);
        app.slots.main_modal_index = region;
        RS_UISlots_CloseModal(&app);
        App_BootWait(&app);
        TEST_CHECK(node_child_count(app.tree, region) == 0);
        printf("PASS: a queued slot mount re-resolves its slot when it runs\n");
    }

    /* IF_SETTAB into the empty slot 7, then clear it with 65535. */
    RS_UISlots_SetTab(&app, 7, 5608);
    App_BootWait(&app);
    assert(RS_UISlots_TabEnabled(&app.slots, 7));
    assert(node_child_count(app.tree, app.slots.side_owner_index[7]) > 0);
    printf("PASS: SetTab(7, 5608) mounted the tab pack\n");
    RS_UISlots_SetTab(&app, 7, 65535);
    App_BootWait(&app);
    assert(!RS_UISlots_TabEnabled(&app.slots, 7));
    assert(node_child_count(app.tree, app.slots.side_owner_index[7]) == 0);
    printf("PASS: SetTab(7, 65535) cleared the tab\n");

    /* IF_OPENSIDE: side modal suppresses the tab subtree via selected-tab -1
     * (host request answered by app_host_request). */
    RS_UISlots_OpenSide(&app, 3917);
    App_BootWait(&app);
    assert(app.slots.side_modal_id == 3917);
    assert(node_child_count(app.tree, app.slots.side_modal_index) > 0);
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        assert(UITree_Host(&app.ui_host, &req) == -1);
    }
    RS_UISlots_CloseModal(&app);
    App_BootWait(&app);
    {
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_SELECTED_TAB };
        assert(UITree_Host(&app.ui_host, &req) == 3);
    }
    printf("PASS: OpenSide/CloseModal toggled tab suppression\n");

    /* IF_OPENCHAT mounts under the chat region and IF_CLOSE clears it. */
    RS_UISlots_OpenChat(&app, 2459);
    App_BootWait(&app);
    assert(app.slots.chat_com_id == 2459);
    assert(node_child_count(app.tree, app.slots.chat_index) > 0);
    RS_UISlots_CloseModal(&app);
    App_BootWait(&app);
    assert(app.slots.chat_com_id == -1);
    printf("PASS: OpenChat/Close cycled the chat dialog\n");

    /*
     * TUT_OPEN: the tutorial component owns the chat region too, and IF_CLOSE
     * IS NOT WHAT TAKES IT DOWN.
     *
     * This is the reference's own arrangement and not a tolerated failure --
     * drawChat is `if (chatInterfaceId !== -1) ... else if (tutComId !== -1)`,
     * and the server side keeps the tutorial in a modal slot of its own that
     * `closeModal` does not touch (LostCity `Player.closeModal` clears
     * modalMain, modalChat and modalSide; only `Player.closeTutorial` writes
     * `TutOpen(-1)`). It is pinned here because the whole live-capture
     * programme was driven by a `~skiptutorial` cheat that called `if_close`
     * and nothing else, and so left the tutorial parchment owning the chat
     * region for the entire run: the message log is not drawn AT ALL while
     * this is mounted, so every plugin that speaks in the chat photographed as
     * a plugin that said nothing -- thirty-seven of the forty-seven live
     * captures taken on that lane's own 2004 frame.
     *
     * The three claims, in the order a reader needs them:
     *   - the tutorial component is what the region shows when no dialogue is;
     *   - a dialogue takes precedence over it and giving the dialogue back
     *     returns the tutorial box rather than leaving the region empty;
     *   - IF_CLOSE leaves it exactly where it was, which is why a drive that
     *     wants the message log has to send TUT_OPEN(-1).
     */
    RS_UISlots_OpenTut(&app, 5608);
    App_BootWait(&app);
    assert(app.slots.tut_com_id == 5608);
    TEST_CHECK(RS_UISlots_ChatRegionIface(&app.slots) == 5608);
    assert(node_child_count(app.tree, app.slots.chat_index) > 0);

    RS_UISlots_OpenChat(&app, 2459);
    App_BootWait(&app);
    TEST_CHECK(RS_UISlots_ChatRegionIface(&app.slots) == 2459);

    RS_UISlots_CloseModal(&app);
    App_BootWait(&app);
    assert(app.slots.chat_com_id == -1);
    TEST_CHECK(app.slots.tut_com_id == 5608);
    TEST_CHECK(RS_UISlots_ChatRegionIface(&app.slots) == 5608);

    RS_UISlots_OpenTut(&app, -1);
    App_BootWait(&app);
    assert(app.slots.tut_com_id == -1);
    TEST_CHECK(RS_UISlots_ChatRegionIface(&app.slots) == -1);
    assert(node_child_count(app.tree, app.slots.chat_index) == 0);
    printf("PASS: TUT_OPEN owns the chat region and only TUT_OPEN(-1) frees it\n");

    /* IF1 button engine: a TOGGLE button whose value script reads varp 173
     * flips it (reference TOGGLE_BUTTON); SELECT snaps to the operand. */
    {
        static int toggle_script[] = { 5, 173, 0 };
        static int* scripts[] = { toggle_script };
        static int lengths[] = { 3 };
        static int operands[] = { 7 };
        int32_t idx = app.slots.main_modal_index;
        int const com_id = 0x7ABC;
        UITree_CompSetComponentId(app.tree, idx, com_id);
        app.tree->id_generation++;
        UITree_CompSetScriptsCount(app.tree, idx, 1);
        UITree_CompSetScripts(app.tree, idx, scripts);
        UITree_CompSetScriptsLengths(app.tree, idx, lengths);
        UITree_CompSetComparatorCount(app.tree, idx, 1);
        UITree_CompSetScriptOperand(app.tree, idx, operands);

        assert(VarPManager_GetVarp(&app.varps, 173) == 0);
        TEST_CHECK(RS_IF1_ApplyButtonClick(&app, com_id, REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE));
        assert(VarPManager_GetVarp(&app.varps, 173) == 1);
        TEST_CHECK(RS_IF1_ApplyButtonClick(&app, com_id, REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE));
        assert(VarPManager_GetVarp(&app.varps, 173) == 0);
        TEST_CHECK(RS_IF1_ApplyButtonClick(&app, com_id, REVCONFIG_MINIMENU_IF_BUTTON_SELECT));
        assert(VarPManager_GetVarp(&app.varps, 173) == 7);
        /* Detach the synthetic behavior before shutdown frees the tree. */
        UITree_CompSetScriptsCount(app.tree, idx, 0);
        UITree_CompSetScripts(app.tree, idx, NULL);
        UITree_CompSetScriptsLengths(app.tree, idx, NULL);
        UITree_CompSetComparatorCount(app.tree, idx, 0);
        UITree_CompSetScriptOperand(app.tree, idx, NULL);
        printf("PASS: IF1 toggle/select buttons drive varps\n");
    }

    /*
     * RS_UISlots_TabGiven: the lane-aware "has the server given this tab",
     * which is what a plugin gameframe asks before it draws an icon.
     *
     * This lane is rung 1's: the 2004 frame carries its own fourteen sidebar
     * mounts, so IF_SETTAB is the whole of it -- and tab 7 stands for a clan
     * chat LostCity never sends, which is the same answer for a different
     * reason.
     */
    TEST_CHECK(RS_UISlots_TabGiven(&app, 3));
    TEST_CHECK(!RS_UISlots_TabGiven(&app, 7));
    TEST_CHECK(!RS_UISlots_TabGiven(&app, -1));
    /* Past the frame's own tabs: no mount, and no profile has named it, so
     * nothing says it is hidden. A frame drawing no icons at all would be a
     * worse wrong than one drawing an icon too many. */
    TEST_CHECK(RS_UISlots_TabGiven(&app, RS_UI_SLOTS_TAB_MAX - 1));
    printf("PASS: TabGiven reads IF_SETTAB on a frame that owns its mounts\n");

    /*
     * Rung 2, on a lane that does not need it: a `sidetab_<n>` role the
     * profile stated is consulted as WELL as rung 1, and either saying hidden
     * is the answer.
     *
     * Built here rather than read from a profile because no bootable lane
     * declares both channels -- osrs239 states the roles and has no sidebar
     * mounts, this one is the other way round -- and the rule that matters is
     * exactly what happens when both speak.
     */
    RS_UISlots_SetTab(&app, 7, 5608);
    App_BootWait(&app);
    {
        /* A dat1 uid is flat -- the pack's root IS 5608, where a dat2 one
         * would be (group << 16) | child. */
        int const packroot = 5608;
        uint16_t const role = UITree_RoleIntern(&app.ui_roles, "sidetab_7");
        struct UITreeRoleMatcher m = { 0 };

        m.kind = UITREE_ROLE_MATCH_ID;
        m.uid = packroot;
        m.member = -1;
        TEST_CHECK(role != 0);
        TEST_CHECK(UITree_RoleAddMatcher(&app.ui_roles, role, &m));
        TEST_CHECK(UITree_RoleNode(app.tree, &app.ui_roles, role) >= 0);
        TEST_CHECK(RS_UISlots_TabGiven(&app, 7));

        /* The semantic hide: what a CS2 IF_SETHIDE on the tab's own node does,
         * applied through the same call the opcode handler makes. */
        TEST_CHECK(UITree_ApplyHide(app.tree, packroot, 1));
        TEST_CHECK(!RS_UISlots_TabGiven(&app, 7));
        TEST_CHECK(RS_UISlots_TabEnabled(&app.slots, 7));
        printf("PASS: TabGiven honours a hidden sidetab_<n> role\n");

        TEST_CHECK(UITree_ApplyHide(app.tree, packroot, 0));
        TEST_CHECK(RS_UISlots_TabGiven(&app, 7));
        RS_UISlots_SetTab(&app, 7, 65535);
        App_BootWait(&app);
    }

    /*
     * And a `sidetab_<n>` that does not resolve is a tab that is not there.
     *
     * The cache-gameframe spelling: a sub-interface the server closed is out of
     * the tree entirely rather than hidden in it, so the role has nothing to
     * find. Stated against a uid nothing will ever mount, because what is under
     * test is the ANSWER to an unresolved chain -- an unmount arranged here
     * would be testing the unmount.
     *
     * Tab 5 is one this frame has and IF_SETTAB has given, so rung 1 says yes:
     * this is also the proof that either authority saying no is enough.
     */
    {
        uint16_t const role = UITree_RoleIntern(&app.ui_roles, "sidetab_5");
        struct UITreeRoleMatcher m = { 0 };

        m.kind = UITREE_ROLE_MATCH_ID;
        m.uid = 0x7FFE0001; /* no lane mounts into the reserved band */
        m.member = -1;
        TEST_CHECK(role != 0);
        TEST_CHECK(UITree_RoleAddMatcher(&app.ui_roles, role, &m));
        TEST_CHECK(UITree_RoleNode(app.tree, &app.ui_roles, role) < 0);
        TEST_CHECK(RS_UISlots_TabEnabled(&app.slots, 5));
        TEST_CHECK(!RS_UISlots_TabGiven(&app, 5));
        printf("PASS: TabGiven reads an unresolved sidetab_<n> as taken away\n");
    }

    /*
     * The blink's PHASE, which two lanes now share.
     *
     * The tutorial points at a tab by not drawing its icon for half of every
     * twenty client cycles (reference drawSidebarIcons: `tutFlashIcon !== n ||
     * loopCycle % 20 < 10`). A dat1 lane learns which tab from TUT_FLASH and a
     * cache lane from a varbit, but there is only one HALF-CYCLE, and a plugin
     * gameframe that has replaced the client's own stones reads it through
     * `cache.tab_flash_hidden` -- so the two must land on the same ten ticks or
     * a provided frame blinks out of step with the chrome it stands in for.
     * This is the one definition both of them go through.
     */
    {
        app.slots.flash_tab = 4;
        TEST_CHECK(!RS_UISlots_FlashDark(0));
        TEST_CHECK(!RS_UISlots_FlashDark(9));
        TEST_CHECK(RS_UISlots_FlashDark(10));
        TEST_CHECK(RS_UISlots_FlashDark(19));
        TEST_CHECK(!RS_UISlots_FlashDark(20));
        TEST_CHECK(RS_UISlots_TabFlashHidden(&app.slots, 4, 10));
        TEST_CHECK(!RS_UISlots_TabFlashHidden(&app.slots, 4, 0));
        /* Every tab that is not the flagged one, whatever the cycle: a caller
         * walking fourteen stones asks about all of them. */
        TEST_CHECK(!RS_UISlots_TabFlashHidden(&app.slots, 3, 10));
        TEST_CHECK(!RS_UISlots_TabFlashHidden(&app.slots, -1, 10));
        app.slots.flash_tab = -1;
        TEST_CHECK(!RS_UISlots_TabFlashHidden(&app.slots, 4, 10));
        printf("PASS: the tutorial blink is ten cycles lit and ten dark, on the flagged tab alone\n");
    }

    App_Shutdown(&app);
    printf("ALL PASS\n");
    return 0;
}
