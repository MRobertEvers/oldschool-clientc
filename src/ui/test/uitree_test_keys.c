#include "test_harness.h"
#include "input/torirs_keymap.h"
#include "uitree_interact.h"

#include <stdlib.h>

/* Give a component an onKey hook. Only script_id is read by the collector. */
/* Op-key slot `slot` of `c`, by value (the bindings are a run in the arena). */
static struct UITreeOpKeyBinding
test_key_slot(
    struct UITree const* tree,
    int c,
    int slot)
{
    struct UITreeOpKeyBinding b;
    (void)UITree_OpKeySlot(tree, c, slot, &b);
    return b;
}

static void
set_on_key(
    struct UITree* tree,
    int32_t idx,
    int script_id)
{
    UITree_HookWriteAt(tree, idx, UITREE_HOOK_ON_KEY, script_id, NULL, 0, 0, NULL, 0);
    UITree_SyncHookMembership(tree, idx);
}

static void
set_on_op(
    struct UITree* tree,
    int32_t idx,
    int script_id)
{
    UITree_HookWriteAt(tree, idx, UITREE_HOOK_ON_OP, script_id, NULL, 0, 0, NULL, 0);
}

static int
key_target_index(
    struct UIInteractOut const* out,
    int component_id)
{
    for( int i = 0; i < out->key_target_count; i++ )
        if( out->key_targets[i].component_id == component_id )
            return i;
    return -1;
}

/* Drive one frame of interaction with the given key events already queued. */
static void
run_frame(
    struct UIInteraction* interact,
    struct UITree* tree,
    struct UITreeHost const* host,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    LibToriRS_Input_End(input);
    UITree_InteractFrame(interact, tree, host, input, 1000, out);
}

/* Spot-check the hand-ported VK -> OSRS table against
 * xrsps-typescript src/client/InputManager.ts OSRS_KEY_MAP. This is the most
 * error-prone artifact in the keyboard path: a transcription slip here silently
 * mis-routes one key with no other symptom. */
static void
test_osrs_keymap(void)
{
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(65) == 48, "VK_A -> 48");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(90) == 64, "VK_Z -> 64");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(48) == 25, "digit 0 -> 25");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(49) == 16, "digit 1 -> 16");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(57) == 24, "digit 9 -> 24");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(8) == 85, "backspace -> 85");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(9) == 80, "tab -> 80");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(13) == 84, "enter -> 84");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(16) == 81, "shift -> 81");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(17) == 82, "ctrl -> 82");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(18) == 86, "alt -> 86");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(27) == 13, "escape -> 13");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(32) == 83, "space -> 83");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(112) == 1, "F1 -> 1");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(123) == 12, "F12 -> 12");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(103) == 230, "numpad 7 -> 230");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(108) == -1, "unmapped numpad gap -> -1");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(127) == 101, "delete -> 101");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(-1) == -1, "negative vk -> -1");
    TEST_ASSERT(LibToriRS_OsrsKeyFromVk(999) == -1, "out-of-range vk -> -1");
}

/* A text that is pasted in one frame, longer than a frame's list: all of it comes, in
 * order, and what is typed in a later frame comes after it. */
static void
test_long_text_is_whole(struct LibToriRS_Input* input)
{
    char const* const text = "a.long.address.of.somebody@a-long-name-of-a-mail-server.example.org";
    char got[128] = { 0 };
    int count = 0;
    bool enter_last = false;

    for( int frame = 0; frame < 8; frame++ )
    {
        LibToriRS_Input_Begin(input, 100 + frame * 20);
        for( int i = 0; frame == 0 && text[i]; i++ )
        {
            LibToriRS_Input_PushKeyEvent(input, 48, 0, 0);
            LibToriRS_Input_PushKeyEvent(input, -1, text[i], 0);
        }
        if( frame == 1 )
            LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);
        if( frame == 2 )
            LibToriRS_Input_Continue(input, 150); /* a frame that waits keeps its keys */
        for( int e = 0; e < input->key_event_count; e++ )
        {
            enter_last = input->key_events[e].key_typed == 84;
            if( input->key_events[e].key_typed == -1 )
                got[count++] = (char)input->key_events[e].key_pressed;
        }
        TEST_ASSERT(
            input->key_event_count <= LIBTORIRS_KEY_EVENT_MAX, "a frame has no more than its list");
    }
    TEST_ASSERT(strcmp(got, text) == 0, "the whole text comes, in order");
    TEST_ASSERT(enter_last, "Enter comes after the text it was typed behind");
    TEST_ASSERT(input->key_events_lost == 0, "none is lost");
}

/* The per-frame queue is cleared by Begin() but held state must survive it. */
static void
test_input_queue_lifecycle(void)
{
    struct LibToriRS_Input storage;
    struct LibToriRS_Input* input = LibToriRS_Input_Init(&storage, 0);

    LibToriRS_Input_Begin(input, 0);
    LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);
    LibToriRS_Input_SetOsrsKeyState(input, 84, 1, 1);
    TEST_ASSERT(input->key_event_count == 1, "event queued");
    TEST_ASSERT(input->osrs_key_held[84] == 1, "held recorded");
    TEST_ASSERT(input->osrs_key_pressed[84] == 1, "press edge recorded");

    LibToriRS_Input_Begin(input, 20);
    TEST_ASSERT(input->key_event_count == 0, "Begin clears the event queue");
    TEST_ASSERT(input->osrs_key_pressed[84] == 0, "Begin clears the press edge");
    TEST_ASSERT(input->osrs_key_held[84] == 1, "Begin preserves held state");

    /* Auto-repeat must not re-arm the press edge, or KEYPRESSED stops being one. */
    LibToriRS_Input_SetOsrsKeyState(input, 84, 1, 0);
    TEST_ASSERT(input->osrs_key_pressed[84] == 0, "auto-repeat does not set the press edge");

    LibToriRS_Input_ClearKeys(input);
    TEST_ASSERT(
        input->osrs_key_held[84] == 0 && input->key_event_count == 0,
        "ClearKeys drops held state and the queue (focus loss)");

    test_long_text_is_whole(input);

    LibToriRS_Input_Begin(input, 60);
    for( int i = 0; i < LIBTORIRS_KEY_EVENT_MAX + 8; i++ )
        LibToriRS_Input_PushKeyEvent(input, -1, 'a', 0);
    LibToriRS_Input_ClearKeys(input);
    LibToriRS_Input_Begin(input, 80);
    TEST_ASSERT(input->key_event_count == 0, "ClearKeys drops the waiting keys too");
}

void
test_key_dispatch(void)
{
    printf("TEST: keyboard broadcast / op-key bindings\n");

    test_osrs_keymap();
    test_input_queue_lifecycle();

    struct UITree* tree = UITree_New(32);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);

    int32_t layer = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 400, 300);
    /* Two handlers at disjoint positions: neither is under the cursor. */
    int32_t left = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 11, 0, 0, 40, 40);
    int32_t right = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 12, 300, 200, 40, 40);
    /* Zero-size: clipped to nothing, so not collected (the rev-239 update walk
     * skips an IF3 component with an empty clipped rect before its onKey,
     * class415.java:291-307 / 1096). */
    int32_t empty = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 13, 10, 10, 0, 0);
    /* Its own box is fine but a clipping layer cuts it out of view: a 50x50
     * layer with the handler at 100,100 inside it. */
    int32_t small = UITree_TestPushXy(tree, layer, UIELEM_RS_LAYER, 15, 0, 0, 50, 50);
    int32_t cut = UITree_TestPushXy(tree, small, UIELEM_RS_RECT, 16, 100, 100, 20, 20);
    /* Partly inside the same layer: collected. */
    int32_t edge = UITree_TestPushXy(tree, small, UIELEM_RS_RECT, 17, 40, 40, 20, 20);
    /* Under a hidden parent: pruned. */
    int32_t hidden_parent = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 20, 0, 0, 100, 100);
    int32_t hidden_child = UITree_TestPushXy(tree, hidden_parent, UIELEM_RS_RECT, 21, 0, 0, 10, 10);
    /* No onKey hook at all: never collected. */
    int32_t plain = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 14, 50, 50, 10, 10);

    set_on_key(tree, left, 100);
    set_on_key(tree, right, 101);
    set_on_key(tree, empty, 102);
    set_on_key(tree, hidden_child, 103);
    set_on_key(tree, cut, 104);
    set_on_key(tree, edge, 105);
    (void)plain;
    UITree_CompSetHide(tree, hidden_parent, 1);

    UITree_TestResolve(tree);

    /* --- broadcast, not a hit test ------------------------------------- */
    input = LibToriRS_Input_Init(&input_storage, 0);
    LibToriRS_Input_Begin(input, 0);
    LibToriRS_Input_PushMouseMove(input, 200, 150); /* over neither handler */
    LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);  /* Enter */
    run_frame(&interact, tree, &host, input, &out);

    TEST_ASSERT(out.key_event_count == 1, "one key event forwarded");
    TEST_ASSERT(key_target_index(&out, 11) >= 0, "left handler collected though not hovered");
    TEST_ASSERT(key_target_index(&out, 12) >= 0, "right handler collected though not hovered");
    TEST_ASSERT(key_target_index(&out, 13) < 0, "zero-size handler not collected (clipped to nothing)");
    TEST_ASSERT(key_target_index(&out, 16) < 0, "handler a clipping layer cuts out of view not collected");
    TEST_ASSERT(key_target_index(&out, 17) >= 0, "handler partly inside its clipping layer collected");
    TEST_ASSERT(key_target_index(&out, 21) < 0, "handler under hidden parent pruned");
    TEST_ASSERT(key_target_index(&out, 14) < 0, "component without onKey not collected");
    TEST_ASSERT(out.key_target_count == 3, "exactly the three handlers with something on screen");
    TEST_ASSERT(out.intent_count == 0, "a key-only frame pushes no click/hover intents");

    /* Event context is the mouse relative to each component's drawn origin. */
    {
        int li = key_target_index(&out, 11);
        int ri = key_target_index(&out, 12);
        TEST_ASSERT(
            out.key_targets[li].node_index == left &&
                out.key_targets[li].node_incarnation == UITree_CompIncarnation(tree, left),
            "key target retains the exact collected node incarnation");
        TEST_ASSERT(
            out.key_targets[ri].node_index == right &&
                out.key_targets[ri].node_incarnation == UITree_CompIncarnation(tree, right),
            "each broadcast target carries its own exact occupant");
        TEST_ASSERT(
            out.key_mouse_x - out.key_targets[li].abs_x == 200, "left rel x = mouse - abs");
        TEST_ASSERT(
            out.key_mouse_x - out.key_targets[ri].abs_x == 200 - 300, "right rel x = mouse - abs");
    }

    /* --- hiding the node itself also prunes it -------------------------- */
    UITree_CompSetHide(tree, left, 1);
    LibToriRS_Input_Begin(input, 20);
    LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(key_target_index(&out, 11) < 0, "self-hidden handler pruned");
    UITree_CompSetHide(tree, left, 0);

    /* --- an open Choose Option menu has the pointer, not the keys ------- */
    interact.minimenu.visible = true;
    interact.minimenu.x = 180;
    interact.minimenu.y = 140;
    interact.minimenu.width = 100;
    interact.minimenu.height = 60;
    LibToriRS_Input_Begin(input, 30);
    LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.key_event_count == 1, "a key typed while a menu is open is forwarded");
    TEST_ASSERT(key_target_index(&out, 11) >= 0, "to the handlers, as without the menu");
    interact.minimenu.visible = false;

    /* --- empty queue is a no-op ----------------------------------------- */
    LibToriRS_Input_Begin(input, 40);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.key_target_count == 0, "no key events -> no targets collected");
    TEST_ASSERT(out.key_event_count == 0, "no key events -> none forwarded");

    /* --- ordering and fan-out preserved --------------------------------- */
    LibToriRS_Input_Begin(input, 60);
    LibToriRS_Input_PushKeyEvent(input, -1, 'a', 0);
    LibToriRS_Input_PushKeyEvent(input, -1, 'b', 0);
    LibToriRS_Input_PushKeyEvent(input, 85, 0, 0);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.key_event_count == 3, "all three events forwarded");
    TEST_ASSERT(
        out.key_events[0].key_pressed == 'a' && out.key_events[1].key_pressed == 'b',
        "character events keep arrival order");
    TEST_ASSERT(
        out.key_events[0].key_typed == -1,
        "character event carries no key code (see LibToriRS_KeyEvent)");
    TEST_ASSERT(
        out.key_events[2].key_typed == 85 && out.key_events[2].key_pressed == 0,
        "key-code event carries no character");

    /* --- key burst must not evict click/hover intents -------------------- */
    {
        struct UITree* big = UITree_New(UI_KEY_TARGET_MAX + 16);
        struct UIInteraction big_interact;
        struct UIInteractOut big_out;
        UIInteraction_Init(&big_interact);
        for( int i = 0; i < UI_KEY_TARGET_MAX + 8; i++ )
        {
            int32_t idx = UITree_TestPushXy(big, -1, UIELEM_RS_RECT, 1000 + i, 0, 0, 5, 5);
            set_on_key(big, idx, 200 + i);
        }
        UITree_TestResolve(big);

        LibToriRS_Input_Begin(input, 80);
        LibToriRS_Input_PushKeyEvent(input, 84, 0, 0);
        LibToriRS_Input_End(input);
        UITree_InteractFrame(&big_interact, big, &host, input, 1000, &big_out);
        TEST_ASSERT(
            big_out.key_target_count == UI_KEY_TARGET_MAX,
            "key targets clamp at UI_KEY_TARGET_MAX rather than overflowing");
        UITree_Free(big);
    }

    /* --- op-key bindings ------------------------------------------------- */
    {
        int const chars[UITREE_OPKEY_PAIR_MAX] = { 0, 0, 0, 0, 0 };        /* modifier flags */
        int const codes[UITREE_OPKEY_PAIR_MAX] = { -1, -1, -1, -1, -1 };

        set_on_op(tree, right, 555);
        /* Clearing is a successful operation, so this reports true; what makes
         * it a clear rather than a bind is that the slot ends up unbound. */
        TEST_ASSERT(
            UITree_ApplyOpKey(tree, 12, 3, chars, codes, 1),
            "negative first key code is accepted");
        TEST_ASSERT(
            !test_key_slot(tree, right, 2).bound &&
                !UITree_OpKeysBound(tree, right),
            "negative first key code clears the slot rather than binding it");

        {
            int const bind_chars[UITREE_OPKEY_PAIR_MAX] = { 0, 0, 0, 0, 0 };
            int const bind_codes[UITREE_OPKEY_PAIR_MAX] = { 1, 0, 0, 0, 0 };
            TEST_ASSERT(
                UITree_ApplyOpKey(tree, 12, 3, bind_chars, bind_codes, 1), "bind F1 to op 3");
            /* The cache's pair is (key code, modifiers): All Settings'
             * `if_setopkey(2, ^key_escape, 0, close)` binds Escape (13), no
             * modifier -- not key code 0. Op 2 here, with shift required on a
             * second slot (flag 0x4). */
            int const esc_mods[UITREE_OPKEY_PAIR_MAX] = { 0, 0, 0, 0, 0 };
            int const esc_codes[UITREE_OPKEY_PAIR_MAX] = { 13, 0, 0, 0, 0 };
            int const shift_mods[UITREE_OPKEY_PAIR_MAX] = { 0x4, 0, 0, 0, 0 };
            int const shift_codes[UITREE_OPKEY_PAIR_MAX] = { 48, 0, 0, 0, 0 }; /* A */
            TEST_ASSERT(UITree_ApplyOpKey(tree, 12, 2, esc_mods, esc_codes, 1), "bind Escape to op 2");
            TEST_ASSERT(UITree_ApplyOpKey(tree, 12, 5, shift_mods, shift_codes, 1), "bind shift+A to op 5");
            TEST_ASSERT(
                test_key_slot(tree, right, 1).key_codes[0] == 13 &&
                    test_key_slot(tree, right, 1).key_mods[0] == 0,
                "Escape slot stores key code 13, modifiers 0");

            LibToriRS_Input_Begin(input, 90);
            LibToriRS_Input_PushKeyEvent(input, 13, 0, 0);
            run_frame(&interact, tree, &host, input, &out);
            TEST_ASSERT(out.intent_count == 1 && out.intents[0].op_index == 2 && out.intents[0].is_op_key,
                "Escape fires op 2 as an op key");

            /* The key input mode gates which op-key components answer (deob
             * var35): none; another component only (the world map search's
             * activecomponent); this one; then all again. */
            {
                static int const modes[3] = { UITREE_KEY_INPUT_NONE, UITREE_KEY_INPUT_COMPONENT,
                                              UITREE_KEY_INPUT_COMPONENT };
                static int const targets[3] = { 0, 99, 12 };
                static int const fires[3] = { 0, 0, 1 };
                for( int m = 0; m < 3; m++ )
                {
                    tree->key_input_mode = modes[m];
                    tree->key_input_target = targets[m];
                    LibToriRS_Input_Begin(input, 91);
                    LibToriRS_Input_PushKeyEvent(input, 13, 0, 0);
                    run_frame(&interact, tree, &host, input, &out);
                    TEST_ASSERT((out.intent_count == 1) == fires[m],
                        "key input mode gates the op key (none: no; another component: no; this one: yes)");
                }
                tree->key_input_mode = UITREE_KEY_INPUT_ALL;
            }

            LibToriRS_Input_Begin(input, 92);
            LibToriRS_Input_PushKeyEvent(input, 48, 0, 0);
            run_frame(&interact, tree, &host, input, &out);
            TEST_ASSERT(out.intent_count == 0, "A without shift does not fire a shift-bound op");

            LibToriRS_Input_Begin(input, 94);
            LibToriRS_Input_SetOsrsKeyState(input, TORIRS_OSRSKEY_SHIFT, 1, 1);
            LibToriRS_Input_PushKeyEvent(input, 48, 0, 0);
            run_frame(&interact, tree, &host, input, &out);
            TEST_ASSERT(out.intent_count == 1 && out.intents[0].op_index == 5, "shift+A fires op 5");
            LibToriRS_Input_SetOsrsKeyState(input, TORIRS_OSRSKEY_SHIFT, 0, 0);

            int const none[UITREE_OPKEY_PAIR_MAX] = { -1, -1, -1, -1, -1 };
            (void)UITree_ApplyOpKey(tree, 12, 2, esc_mods, none, 1);
            (void)UITree_ApplyOpKey(tree, 12, 5, esc_mods, none, 1);
        }
        TEST_ASSERT(UITree_OpKeysBound(tree, right), "has_bindings set after bind");
        TEST_ASSERT(
            UITree_ApplyOpKey(tree, 12, 0, NULL, NULL, 1) == false, "op_index 0 is out of range");
        TEST_ASSERT(
            UITree_ApplyOpKey(tree, 12, UITREE_OPKEY_SLOTS + 1, NULL, NULL, 1) == false,
            "op_index past the last slot is out of range");

        /* F1 (OSRS code 1) fires on_op with the bound op index. */
        LibToriRS_Input_Begin(input, 100);
        LibToriRS_Input_PushKeyEvent(input, 1, 0, 0);
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.intent_count == 1, "matching op key pushes exactly one intent");
        TEST_ASSERT(out.intents[0].component_id == 12, "intent targets the bound component");
        TEST_ASSERT(out.intents[0].op_index == 3, "intent reports the bound op index");
        TEST_ASSERT(
            out.intents[0].has_hook && out.intents[0].hook_node == right &&
                out.intents[0].hook_kind == UITREE_HOOK_ON_OP,
            "op key dispatches through on_op");

        /* A different key does not fire it. */
        LibToriRS_Input_Begin(input, 120);
        LibToriRS_Input_PushKeyEvent(input, 2, 0, 0); /* F2 */
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.intent_count == 0, "unbound key does not fire the op");

        /* ignore_held suppresses OS auto-repeat but not a fresh press. */
        TEST_ASSERT(UITree_ApplyOpKeyIgnoreHeld(tree, 12, 3), "set ignore-held");
        LibToriRS_Input_Begin(input, 140);
        LibToriRS_Input_PushKeyEvent(input, 1, 0, 1); /* repeat */
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.intent_count == 0, "ignore_held suppresses auto-repeat");

        LibToriRS_Input_Begin(input, 160);
        LibToriRS_Input_PushKeyEvent(input, 1, 0, 0); /* fresh press */
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.intent_count == 1, "ignore_held still allows a fresh press");

        /* Rate config round-trips. */
        TEST_ASSERT(UITree_ApplyOpKeyRate(tree, 12, 3, 5, 1), "set op key rate");
        TEST_ASSERT(
            test_key_slot(tree, right, 2).rate == 5 &&
                test_key_slot(tree, right, 2).rate_enabled == 1,
            "rate and enabled stored");
    }

    /* --- CcCopy must clone op keys -------------------------------------- */
    {
        struct UITree* copy_tree = UITree_New(16);
        int32_t parent = UITree_TestPushXy(copy_tree, -1, UIELEM_RS_LAYER, 30, 0, 0, 100, 100);
        struct UITreeNodeSpec spec;
        int const bind_chars[UITREE_OPKEY_PAIR_MAX] = { 'q', 0, 0, 0, 0 };
        int const bind_codes[UITREE_OPKEY_PAIR_MAX] = { 7, 0, 0, 0, 0 };
        int32_t src_idx;

        memset(&spec, 0, sizeof(spec));
        spec.type = UIELEM_RS_RECT;
        spec.component_id = 31;
        spec.width = 10;
        spec.height = 10;
        src_idx = UITree_Push(copy_tree, parent, &spec);
        TEST_ASSERT(src_idx >= 0, "template child pushed");
        TEST_ASSERT(
            UITree_ApplyOpKey(copy_tree, 31, 2, bind_chars, bind_codes, 1),
            "bind op key on the template");

        {
            /* Mirror what CC_COPY does through the tree API. */
            int32_t dst_idx;
            spec.component_id = 32;
            dst_idx = UITree_Push(copy_tree, parent, &spec);
            TEST_ASSERT(dst_idx >= 0, "copy target pushed");
            UITree_OpKeysCopy(copy_tree, dst_idx, src_idx);
            TEST_ASSERT(
                UITree_CompOpKeys(copy_tree, dst_idx) != UITree_CompOpKeys(copy_tree, src_idx),
                "the copy has its own run");
            TEST_ASSERT(
                UITree_OpKeysBound(copy_tree, dst_idx) && test_key_slot(copy_tree, dst_idx, 1).bound &&
                    test_key_slot(copy_tree, dst_idx, 1).key_mods[0] == 'q' &&
                    test_key_slot(copy_tree, dst_idx, 1).key_codes[0] == 7,
                "op keys survive a component copy");
            UITree_OpKeysRelease(copy_tree, dst_idx);
        }
        UITree_Free(copy_tree);
    }

    UITree_Free(tree);
}

/*
 * A press and its release in ONE frame still click.
 *
 * The touch layer pushes move, down and up together (a finger has no hover to
 * watch), and a mouse clicked faster than a frame does the same. A component
 * with on_op fires on the press edge and tells the release to stay quiet, so
 * the bridge, returning only the release's result, said "clicked nothing" --
 * and the mobile chrome's every tab and orb was dead to a tap while a long
 * press (a right click) still worked. The second tap guards the latch that
 * swallows a press-edge click's release: armed for a release still to come,
 * it swallowed the NEXT tap instead.
 */
void
test_same_frame_press_release_clicks(void)
{
    struct UITree* tree = UITree_New(8);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;
    int tap;

    printf("TEST: a press and its release in one frame click (a finger's tap)\n");

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);
    {
        int32_t layer = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 400, 300);
        int32_t button = UITree_TestPushXy(tree, layer, UIELEM_RS_RECT, 11, 100, 100, 40, 40);
        set_on_op(tree, button, 200);
        UITree_CompSetClickMask(tree, button, 1u); /* op1 */
    }
    UITree_TestResolve(tree);
    input = LibToriRS_Input_Init(&input_storage, 0);

    for( tap = 0; tap < 3; tap++ )
    {
        LibToriRS_Input_Begin(input, (uint64_t)(1000 + tap * 700));
        LibToriRS_Input_PushMouseMove(input, 120, 120);
        LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 120, 120);
        LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 120, 120);
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.clicked_com_id == 11, "every tap clicks the button under the finger");
        TEST_ASSERT(!interact.swallow_left_click,
            "no release is owed after a tap, so nothing is latched to swallow the next one");
        /* The finger lifted: the frame after a tap has no pointer and no
         * buttons, like the touch layer's mouse-leave. */
        LibToriRS_Input_Begin(input, (uint64_t)(1000 + tap * 700 + 100));
        LibToriRS_Input_PushMouseLeave(input);
        run_frame(&interact, tree, &host, input, &out);
        TEST_ASSERT(out.clicked_com_id < 0, "the idle frame after a tap clicks nothing");
    }

    UITree_Free(tree);
}

/*
 * A held finger inside a scrollable layer scrolls it (UIInteraction::
 * touch_scroll): the layer moves by the finger's travel, the row under the
 * finger is never pressed, and the lift is not a click. A tap in the same
 * layer still clicks its row, and a mouse (touch_scroll off) still presses.
 */
void
test_touch_swipe_scrolls_layer(void)
{
    struct UITree* tree = UITree_New(8);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;
    int32_t list;
    int32_t row;

    printf("TEST: a held finger inside a scrollable layer scrolls it\n");

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);
    interact.touch_scroll = 1;
    list = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 200, 100);
    row = UITree_TestPushXy(tree, list, UIELEM_RS_RECT, 11, 0, 20, 200, 20);
    set_on_op(tree, row, 200);
    UITree_CompSetClickMask(tree, row, 1u);
    UITree_TestResolve(tree);
    TEST_ASSERT(UITree_SetScrollSizeAt(tree, list, 200, 400), "the list is taller than its box");
    /* The cache hangs the scrollbar's own handler on the CONTENT layer
     * (scrollbar_vertical_31: `if_setonscrollwheel(..., $content)`). */
    UITree_HookWriteAt(tree, list, UITREE_HOOK_ON_SCROLL_WHEEL, 77, NULL, 0, 0, NULL, 0);
    UITree_SyncHookMembership(tree, list);
    TEST_ASSERT(UITree_ScrollLayerNeedsVertical(tree, list), "and so needs scrolling");
    input = LibToriRS_Input_Init(&input_storage, 0);

    /* The finger lands on the row and is held (the touch layer's drag press). */
    LibToriRS_Input_Begin(input, 1000);
    LibToriRS_Input_PushMouseMove(input, 100, 30);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 100, 30);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_com_id < 0, "the row under a held finger is not pressed");
    TEST_ASSERT(interact.ts_layer == list, "the list owns the gesture");

    /* It travels 50 px up the screen: the list scrolls down by 50. */
    LibToriRS_Input_Begin(input, 1050);
    LibToriRS_Input_PushMouseMove(input, 100, -20);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(UITree_CompScrollY(tree, list) == 50, "the layer scrolled by the finger's travel");
    TEST_ASSERT(out.clicked_com_id < 0, "still no click");
    /* And the interface is told, so a script-drawn scrollbar's dragger can
     * follow: the list's own onScrollWheel handler, with a zero step. */
    {
        int found = 0;
        for( int i = 0; i < out.intent_count; i++ )
        {
            if( out.intents[i].component_id != 10 || !out.intents[i].has_hook )
                continue;
            if( UIIntent_Hook(tree, &out.intents[i]).script_id != 77 )
                continue;
            found = 1;
            TEST_ASSERT(out.intents[i].has_event_mouse, "the notify carries an event mouse");
            TEST_ASSERT(out.intents[i].event_mouse_y == 0, "and a zero wheel step");
        }
        TEST_ASSERT(found, "the swipe notifies the list's scroll handler");
    }

    /* Past the end: clamped. */
    LibToriRS_Input_Begin(input, 1100);
    LibToriRS_Input_PushMouseMove(input, 100, -900);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(UITree_CompScrollY(tree, list) == 300, "the scroll is clamped to the content");

    /* The lift is the gesture's, not a click. */
    LibToriRS_Input_Begin(input, 1150);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 100, -900);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_com_id < 0, "lifting after a swipe clicks nothing");
    TEST_ASSERT(interact.ts_layer < 0, "the gesture is over");

    /* A tap on the row (press and release together) still clicks it. */
    LibToriRS_Input_Begin(input, 1300);
    LibToriRS_Input_PushMouseLeave(input);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(UITree_SetScrollPosAt(tree, list, 0, 0), "back to the top");
    LibToriRS_Input_Begin(input, 1400);
    LibToriRS_Input_PushMouseMove(input, 100, 30);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 100, 30);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 100, 30);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_com_id == 11, "a tap in a scrollable list still clicks its row");

    /* A mouse: no swipe, the press reaches the row. */
    interact.touch_scroll = 0;
    LibToriRS_Input_Begin(input, 1500);
    LibToriRS_Input_PushMouseLeave(input);
    run_frame(&interact, tree, &host, input, &out);
    LibToriRS_Input_Begin(input, 1600);
    LibToriRS_Input_PushMouseMove(input, 100, 30);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 100, 30);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_com_id == 11, "a mouse press still presses the row");

    LibToriRS_Input_Begin(input, 1650);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 100, 30);
    run_frame(&interact, tree, &host, input, &out);

    UITree_Free(tree);
}

/*
 * A held finger on something draggable inside a scrollable layer drags it;
 * the layer does not move.
 *
 * The bank: every item is draggable and sits in a list taller than its box,
 * and the swipe took every press in that list -- so an item could not be
 * picked up by touch, and the bank slid under the finger instead. In the
 * reference a dragged object never scrolls its list; the bank's own onDrag
 * (bankmain_dragscroll) scrolls it when the pointer is held at the list's
 * edge. So the press goes to the drag path and onDrag fires, with the list
 * where it was. A press beside the slot, on the list's blank space, still
 * swipes.
 */
void
test_touch_drag_on_draggable_does_not_swipe(void)
{
    struct UITree* tree = UITree_New(8);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;
    int32_t list;
    int32_t slot;
    int found;

    printf("TEST: a held finger on a draggable slot drags it, not its list\n");

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);
    interact.touch_scroll = 1;
    list = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 200, 100);
    slot = UITree_TestPushXy(tree, list, UIELEM_RS_RECT, 11, 0, 20, 36, 32);
    set_on_op(tree, slot, 200);
    UITree_CompSetClickMask(tree, slot, 1u);
    UITree_CompSetDraggable(tree, slot, 1);
    UITree_CompSetDragDeadZone(tree, slot, 0);
    UITree_CompSetDragDeadTime(tree, slot, 0);
    UITree_HookWriteAt(tree, slot, UITREE_HOOK_ON_DRAG, 284, NULL, 0, 0, NULL, 0);
    UITree_SyncHookMembership(tree, slot);
    UITree_TestResolve(tree);
    TEST_ASSERT(UITree_SetScrollSizeAt(tree, list, 200, 400), "the list is taller than its box");
    TEST_ASSERT(UITree_ScrollLayerNeedsVertical(tree, list), "and so needs scrolling");
    input = LibToriRS_Input_Init(&input_storage, 0);

    /* The finger lands on the slot and is held (the touch layer's drag press). */
    LibToriRS_Input_Begin(input, 1000);
    LibToriRS_Input_PushMouseMove(input, 18, 36);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 18, 36);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(interact.ts_layer < 0, "the list does not take a press on a draggable");
    TEST_ASSERT(interact.input_state.drag_source_idx == slot, "the slot is armed to drag");

    /* It travels 40 px up the screen: the slot is dragged, the list stays. */
    LibToriRS_Input_Begin(input, 1050);
    LibToriRS_Input_PushMouseMove(input, 18, -4);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(interact.input_state.drag_active, "the slot is being dragged");
    TEST_ASSERT(UITree_CompScrollY(tree, list) == 0, "the list did not scroll under it");
    found = 0;
    for( int i = 0; i < out.intent_count; i++ )
        if( out.intents[i].component_id == 11 && out.intents[i].has_hook &&
            UIIntent_Hook(tree, &out.intents[i]).script_id == 284 )
            found = 1;
    TEST_ASSERT(found, "the slot's onDrag ran (that is what scrolls at the edge)");

    LibToriRS_Input_Begin(input, 1100);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 18, -4);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(!interact.input_state.drag_active, "the drop ends the drag");

    /* Beside the slot -- the list's blank space -- a held finger still swipes. */
    LibToriRS_Input_Begin(input, 1200);
    LibToriRS_Input_PushMouseLeave(input);
    run_frame(&interact, tree, &host, input, &out);
    LibToriRS_Input_Begin(input, 1300);
    LibToriRS_Input_PushMouseMove(input, 150, 60);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 150, 60);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(interact.ts_layer == list, "the blank space beside it still swipes the list");
    LibToriRS_Input_Begin(input, 1350);
    LibToriRS_Input_PushMouseMove(input, 150, 30);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(UITree_CompScrollY(tree, list) == 30, "and the list follows the finger");
    LibToriRS_Input_Begin(input, 1400);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 150, 30);
    run_frame(&interact, tree, &host, input, &out);

    UITree_Free(tree);
}

/*
 * Feedback overlays never take a click.
 *
 * The touch marker ("inkwell") is a 64x64 late root sibling parked at the
 * canvas origin, and UITree_HitTestInteractive lets a later root's hit beat an
 * earlier one -- so while it was missing from the pass-through switch it won
 * every hit test it covered. On the mobile gameframe that corner holds the
 * logout, chat and keyboard stones: a TAP on them resolved to the marker and
 * ran nothing, while a long press still worked (the minimenu is built from
 * components carrying ops and never sees this node).
 */
void
test_feedback_overlay_never_takes_a_click(void)
{
    struct UITree* tree = UITree_New(8);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;
    int32_t button;

    printf("TEST: a feedback overlay over a button does not take its click\n");

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);
    {
        int32_t panel = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 200, 200);
        button = UITree_TestPushXy(tree, panel, UIELEM_RS_RECT, 11, 10, 10, 40, 40);
        set_on_op(tree, button, 200);
        UITree_CompSetClickMask(tree, button, 1u);
        /* The marker: its own root, pushed last, over the button. */
        (void)UITree_TestPushXy(tree, -1, UIELEM_BUILTIN_INKWELL, -1, 0, 0, 64, 64);
    }
    UITree_TestResolve(tree);

    /* The predicate itself, because the walk above asks the HOST whether the
     * marker is showing and this harness always answers no -- so only this
     * assertion actually fails when the marker is interactive again. */
    {
        int32_t marker = -1;
        for( uint32_t i = 0; i < tree->component_count; i++ )
            if( UITree_CompType(tree, i) == UIELEM_BUILTIN_INKWELL )
                marker = (int32_t)i;
        TEST_ASSERT(marker >= 0, "the marker is in the tree");
        TEST_ASSERT(
            UITree_ComponentIsPassThrough(tree, marker, &host),
            "the marker is pass-through, so a hit test walks past it");
    }
    TEST_ASSERT(
        UITree_HitTestInteractive(tree, &host, 20, 20) == button,
        "the hit under the marker is the button beneath it");

    input = LibToriRS_Input_Init(&input_storage, 0);
    LibToriRS_Input_Begin(input, 1000);
    LibToriRS_Input_PushMouseMove(input, 20, 20);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 20, 20);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 20, 20);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_com_id == 11, "and the tap runs the button, not the marker");

    UITree_Free(tree);
}

/*
 * A plugin-owned control has no component id. Its click must still be
 * reported -- by node -- or the app sees neither a UI click (id -1) nor a
 * world click (the interactive hit closed the world gate) and the press is
 * lost. Arming is the real owned-widget operation API; an unarmed owned text
 * stays decoration and the click falls through to the world.
 */
void
test_owned_control_click_reports_node(void)
{
    struct UITree* tree = UITree_New(8);
    struct TestHostState hstate;
    struct UITreeHost host;
    struct UIInteraction interact;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    struct UIInteractOut out;
    int32_t layer, own;

    printf("TEST: a click on an armed plugin-owned control is reported by node\n");

    UITree_TestHostInit(&host, &hstate);
    UIInteraction_Init(&interact);
    layer = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, 10, 0, 0, 400, 300);
    own = UITree_WidgetCreateText(tree, UITree_RefAt(tree, layer), 7, "button", 0);
    TEST_ASSERT(own >= 0, "owned control created");
    UITree_WidgetSetPosition(tree, UITree_RefAt(tree, own), 7, 100, 100);
    UITree_TestResolve(tree);
    input = LibToriRS_Input_Init(&input_storage, 0);

    LibToriRS_Input_Begin(input, 1000);
    LibToriRS_Input_PushMouseMove(input, 120, 108);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 120, 108);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 120, 108);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_node < 0 && out.clicked_com_id < 0 && out.left_click_miss,
        "an unarmed owned text is decoration: the click falls through to the world");

    TEST_ASSERT(UITree_WidgetSetOperation(tree, UITree_RefAt(tree, own), 7, 5, 1, "Press"), "owner arms the control");
    LibToriRS_Input_Begin(input, 2000);
    LibToriRS_Input_PushMouseMove(input, 120, 108);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 120, 108);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 120, 108);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_node == own && out.clicked_incarnation == UITree_CompIncarnation(tree, own),
        "the click on an armed owned control is reported by node identity");
    TEST_ASSERT(out.clicked_com_id < 0, "an owned control still has no component id");
    TEST_ASSERT(!out.left_click_miss, "an owned control's click is not a world click");

    TEST_ASSERT(UITree_WidgetSetOperation(tree, UITree_RefAt(tree, own), 7, 0, 1, ""), "owner disarms the control");
    LibToriRS_Input_Begin(input, 3000);
    LibToriRS_Input_PushMouseMove(input, 120, 108);
    LibToriRS_Input_PushMouseDown(input, TORIRSM_LEFT, 120, 108);
    LibToriRS_Input_PushMouseUp(input, TORIRSM_LEFT, 120, 108);
    run_frame(&interact, tree, &host, input, &out);
    TEST_ASSERT(out.clicked_node < 0 && out.left_click_miss, "a disarmed control falls through again");
    UITree_Free(tree);
}
