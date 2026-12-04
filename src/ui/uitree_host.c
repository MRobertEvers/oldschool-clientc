#include "uitree_host.h"

#include "uitree_minimenu.h"
#include "uitree_scroll.h"

#include <assert.h>
#include <string.h>

_Static_assert(UITREE_HOST_INPUT_DOMAIN_COUNT > 0, "host input stamp needs a domain");
_Static_assert(UITREE_HOST_INPUT_DOMAIN_COUNT < 32, "host input mask is uint32_t");

void
UITree_HostInit(struct UITreeHost* host)
{
    assert(host);
    memset(host, 0, sizeof(*host));
}

UITreeHostInputMask
UITree_HostRequestInputMask(enum UITreeHostRequestKind kind)
{
    UITreeHostInputMask const client = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CLIENT_STATE);
    UITreeHostInputMask const camera = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CAMERA);
    UITreeHostInputMask const pointer = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER);
    UITreeHostInputMask const inventory = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_INVENTORY);
    UITreeHostInputMask const assets = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_ASSETS);
    UITreeHostInputMask const world = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD);
    UITreeHostInputMask const animation = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_ANIMATION);
    UITreeHostInputMask const overlays = UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_OVERLAYS);

    switch( kind )
    {
    /* Commands mutate the host but contribute no value to the current emit.
     * Their authoritative implementations must bump the affected input epoch. */
    case UITREE_HOST_APPLY_BUTTON_CLICK:
    case UITREE_HOST_SET_SELECTED_TAB:
    case UITREE_HOST_SET_INV_SOURCE_SLOT:
    case UITREE_HOST_CYCLE_CHAT_FILTER_MODE:
    case UITREE_HOST_BEGIN_OVERLAYS:
    case UITREE_HOST_TITLE_ACTION:
        return 0;

    /* CS1 can read both ordinary client variables and inventory counts. */
    case UITREE_HOST_IS_ACTIVE:
    case UITREE_HOST_EVAL_TEXT_PLACEHOLDER:
        return client | inventory;

    case UITREE_HOST_GET_SELECTED_TAB:
    case UITREE_HOST_GET_TAB_ENABLED:
    case UITREE_HOST_GET_CHAT_FILTER_MODE:
    case UITREE_HOST_GET_CHAT_STATE:
    case UITREE_HOST_GET_IF_EVENTS:
        return client;

    case UITREE_HOST_GET_CAMERA_YAW:
        return camera;

    case UITREE_HOST_GET_CROSS_ACTIVE:
    case UITREE_HOST_GET_CROSS_ATLAS_FRAME:
    case UITREE_HOST_GET_CROSS_POSITION:
    /* The touch marker answers where the last press landed and which frame of
     * its 400 ms life is showing -- the cross's two inputs exactly. Its
     * ARTWORK is an asset, but that is the separate _SCENE request; this one
     * is live state and must not be retained across a frame. */
    case UITREE_HOST_GET_INKWELL:
        return pointer | animation;

    case UITREE_HOST_GET_MINIMENU_VISIBLE:
    case UITREE_HOST_GET_MINIMENU_STATE:
    case UITREE_HOST_GET_HOVERTEXT_STATE:
        return pointer | client;

    case UITREE_HOST_MEASURE_TEXT:
    case UITREE_HOST_SCENE_SPRITE_HAS:
    case UITREE_HOST_SCENE_FONT_HAS:
    case UITREE_HOST_SCENE_MODEL_HAS:
    case UITREE_HOST_GET_SCROLLBAR_SCENE:
    case UITREE_HOST_GET_STATIC_SPRITE_SCENE:
    case UITREE_HOST_GET_INV_COUNT_FONT:
    case UITREE_HOST_GET_OBJ_NAME:
    case UITREE_HOST_GET_OBJ_ICON_PLAIN:
    case UITREE_HOST_GET_OBJ_ICON_BORDERED:
    /* The inkwell's generated atlas, uploaded once and holding every style and
     * colour -- an asset like any baked pack, however it was drawn. */
    case UITREE_HOST_GET_INKWELL_SCENE:
        return assets;

    case UITREE_HOST_GET_INV_SOURCE_SLOT:
    case UITREE_HOST_GET_INV_SELECTION:
        return inventory;

    case UITREE_HOST_GET_INV_DRAG:
        return pointer | inventory;

    case UITREE_HOST_GET_INV_SELECT_ICON:
        return inventory | assets;

    case UITREE_HOST_GET_MINIMAP_STATE:
        return camera | world | assets;

    case UITREE_HOST_GET_MINIMAP_HIDDEN:
        return client | world;
    case UITREE_HOST_GET_MINIMAP_WALK:
        return client | world;
    /* The SETFOV endpoints and CLAMPFOV bounds are camera state: the client
     * hashes them into the camera signature (app_ui_host.c). */
    case UITREE_HOST_GET_WORLD_LETTERBOX:
        return camera;
    case UITREE_HOST_GET_COMPASS_HIDDEN:
        return world;

    case UITREE_HOST_GET_MULTIWAY:
        return world;

    case UITREE_HOST_GET_REBOOT_TIMER:
    case UITREE_HOST_GET_TAB_FLASH_HIDDEN:
        return client | animation;

    /* Which screen is up, what is typed and what the server replied are all
     * client state; the caret's blink is the clock, which is why the field
     * line also reads animation. Without that bit the gate retains a frame
     * whose caret should have flipped and the cursor freezes. */
    case UITREE_HOST_GET_TITLE_SCREEN:
    case UITREE_HOST_GET_TITLE_MESSAGE:
    case UITREE_HOST_GET_TITLE_PROGRESS:
    case UITREE_HOST_GET_TITLE_TOGGLE:
        return client;

    case UITREE_HOST_GET_TITLE_FIELD:
        return client | animation;

    case UITREE_HOST_GET_TITLE_FLAMES:
        return animation | assets;

    case UITREE_HOST_GET_MINIMAP_DOTS:
    case UITREE_HOST_GET_ENTITY_OVERLAYS:
        return camera | world | overlays;

    case UITREE_HOST_GET_CANVAS_OVERLAYS:
        return overlays;

    case UITREE_HOST_GET_WORLDMAP_TILES:
    case UITREE_HOST_GET_WORLDMAP_OVERVIEW:
        return camera | world | assets | overlays;

    case UITREE_HOST_GET_DEBUG_OVERLAY:
        return overlays | assets;

    case UITREE_HOST_REQUEST_COUNT:
        break;
    }

    /* A new request which has not been classified must make retention more
     * conservative, never make a stale list look reusable. */
    return UITREE_HOST_INPUT_ALL;
}

void
UITree_HostInputsChanged(struct UITreeHost* host, UITreeHostInputMask changed)
{
    assert(host);

    changed &= UITREE_HOST_INPUT_ALL;
    for( int domain = 0; domain < UITREE_HOST_INPUT_DOMAIN_COUNT; domain++ )
    {
        uint64_t* epoch;

        if( !(changed & UITREE_HOST_INPUT_BIT(domain)) )
            continue;
        epoch = &host->input_epoch[domain];
        (*epoch)++;
        /* Keep zero as the initial value. Skipping it also makes a debugger's
         * all-zero stamp unambiguously mean "never changed". */
        if( *epoch == 0 )
            (*epoch)++;
    }
}

bool
UITree_HostPublishInputSignature(
    struct UITreeHost* host,
    enum UITreeHostInputDomain domain,
    uint64_t signature)
{
    UITreeHostInputMask bit;

    assert(host);
    if( domain < 0 || domain >= UITREE_HOST_INPUT_DOMAIN_COUNT )
        return false;
    bit = UITREE_HOST_INPUT_BIT(domain);
    if( (host->input_signature_valid & bit) && host->input_signature[domain] == signature )
        return false;

    host->input_signature[domain] = signature;
    host->input_signature_valid |= bit;
    UITree_HostInputsChanged(host, bit);
    return true;
}

void
UITree_HostInputStampCapture(
    struct UITreeHost const* host,
    UITreeHostInputMask dependencies,
    struct UITreeHostInputStamp* out)
{
    assert(out);

    memset(out, 0, sizeof(*out));
    out->source = host;
    out->dependencies = dependencies & UITREE_HOST_INPUT_ALL;
    assert(host);
    for( int domain = 0; domain < UITREE_HOST_INPUT_DOMAIN_COUNT; domain++ )
        if( out->dependencies & UITREE_HOST_INPUT_BIT(domain) )
            out->epoch[domain] = host->input_epoch[domain];
}

bool
UITree_HostInputStampIsCurrent(
    struct UITreeHostInputStamp const* stamp,
    struct UITreeHost const* host)
{
    assert(stamp);

    if( stamp->source != host )
        return false;
    assert(host);
    for( int domain = 0; domain < UITREE_HOST_INPUT_DOMAIN_COUNT; domain++ )
        if( (stamp->dependencies & UITREE_HOST_INPUT_BIT(domain)) &&
            stamp->epoch[domain] != host->input_epoch[domain] )
            return false;
    return true;
}

int
UITree_Host(struct UITreeHost const* host, struct UITreeHostRequest* req)
{
    assert(req);

    if( host && host->observed_input_mask )
        *host->observed_input_mask |= UITree_HostRequestInputMask(req->kind);

    if( host && host->request )
        return host->request(host->user, req);

    switch( req->kind )
    {
    case UITREE_HOST_IS_ACTIVE:
    case UITREE_HOST_GET_CROSS_ACTIVE:
    case UITREE_HOST_GET_CROSS_ATLAS_FRAME:
    case UITREE_HOST_GET_CROSS_POSITION:
    /* No session, so no touch has landed and there is no atlas to point at --
     * 0 from the state request is "no marker running this frame", which is
     * exactly what the emit reads it as. */
    case UITREE_HOST_GET_INKWELL:
    case UITREE_HOST_GET_INKWELL_SCENE:
    case UITREE_HOST_GET_MINIMENU_VISIBLE:
    case UITREE_HOST_GET_MINIMENU_STATE:
    case UITREE_HOST_GET_HOVERTEXT_STATE:
    case UITREE_HOST_MEASURE_TEXT:
    case UITREE_HOST_SCENE_SPRITE_HAS:
    case UITREE_HOST_SCENE_FONT_HAS:
    case UITREE_HOST_SCENE_MODEL_HAS:
    case UITREE_HOST_GET_INV_SOURCE_SLOT:
    case UITREE_HOST_GET_INV_DRAG:
    case UITREE_HOST_GET_INV_SELECT_ICON:
    case UITREE_HOST_GET_INV_SELECTION:
    case UITREE_HOST_GET_OBJ_ICON_PLAIN:
    case UITREE_HOST_GET_OBJ_ICON_BORDERED:
    /* Hostless answers, all three "no": the server has taken nothing away, the
     * player is not in a multi-combat zone, and no update is pending. Each is
     * the state a tree with no session is genuinely in, not a placeholder. */
    case UITREE_HOST_GET_MINIMAP_HIDDEN:
    case UITREE_HOST_GET_COMPASS_HIDDEN:
    case UITREE_HOST_GET_MULTIWAY:
    case UITREE_HOST_GET_REBOOT_TIMER:
    /* A tree with no session is not on the title screen, has nothing typed,
     * no reply to show and no bar running -- all four are the honest answer
     * rather than a placeholder, and each makes its widget draw nothing. */
    case UITREE_HOST_GET_TITLE_FIELD:
    case UITREE_HOST_GET_TITLE_MESSAGE:
    case UITREE_HOST_GET_TITLE_PROGRESS:
    case UITREE_HOST_GET_TITLE_FLAMES:
    case UITREE_HOST_GET_TITLE_TOGGLE:
    case UITREE_HOST_TITLE_ACTION:
    case UITREE_HOST_GET_MINIMAP_DOTS:
    case UITREE_HOST_BEGIN_OVERLAYS:
    case UITREE_HOST_GET_ENTITY_OVERLAYS:
    case UITREE_HOST_GET_CANVAS_OVERLAYS:
    case UITREE_HOST_GET_WORLDMAP_TILES:
    case UITREE_HOST_GET_WORLDMAP_OVERVIEW:
    case UITREE_HOST_GET_DEBUG_OVERLAY:
    case UITREE_HOST_GET_IF_EVENTS:
        return 0;
    case UITREE_HOST_APPLY_BUTTON_CLICK:
    case UITREE_HOST_SET_SELECTED_TAB:
    case UITREE_HOST_SET_INV_SOURCE_SLOT:
        return 0;
    case UITREE_HOST_EVAL_TEXT_PLACEHOLDER:
    case UITREE_HOST_GET_SELECTED_TAB:
    case UITREE_HOST_GET_CAMERA_YAW:
    case UITREE_HOST_GET_TAB_ENABLED:
    /* 0 = "not hidden", which is the right answer for a tree with no host:
     * nothing is flashing, so nothing is blinked out. */
    case UITREE_HOST_GET_TAB_FLASH_HIDDEN:
    case UITREE_HOST_GET_CHAT_FILTER_MODE:
    case UITREE_HOST_CYCLE_CHAT_FILTER_MODE:
    case UITREE_HOST_GET_CHAT_STATE:
    case UITREE_HOST_GET_OBJ_NAME:
        return 0;
    case UITREE_HOST_GET_SCROLLBAR_SCENE:
    case UITREE_HOST_GET_STATIC_SPRITE_SCENE:
    case UITREE_HOST_GET_MINIMAP_STATE:
    case UITREE_HOST_GET_INV_COUNT_FONT:
        return -1;
    /* The one permission whose polarity runs the other way: 0 here would say
     * the map is inert, which is a state the server has to PUT the session in
     * (MINIMAP_TOGGLE 1, 2 or 4). A tree with no session has had nothing taken
     * away -- the same answer its two neighbours give as 0 -- so it says the
     * click would walk, and the hostless set stays consistent with itself. */
    case UITREE_HOST_GET_MINIMAP_WALK:
        return 1;
    /* A tree with no session has run no VIEWPORT_CLAMPFOV, so nothing cuts the
     * box: the outs keep the whole box the emit walk seeded them with. */
    case UITREE_HOST_GET_WORLD_LETTERBOX:
        return 0;
    /* -1 is "not on the title screen", which 0 could not say: 0 is a real
     * screen (the front menu). */
    case UITREE_HOST_GET_TITLE_SCREEN:
        return -1;
    case UITREE_HOST_REQUEST_COUNT:
        return 0;
    }
    return 0;
}

/*
 * Does the minimenu node have anything to draw: the popup, or the afterimage
 * of the row it just dispatched? Both gates below ask this. The INPUT gate
 * (uitree_input.c) asks the VISIBLE request alone on purpose -- a fading row
 * must not make the node interactive, the way the cross node once was for the
 * 400 ms of its marker.
 */
static bool
uitree_host_minimenu_drawn(struct UITreeHost const* host)
{
    struct UIMinimenu const* menu = NULL;
    struct UITreeHostRequest visible = { .kind = UITREE_HOST_GET_MINIMENU_VISIBLE };
    struct UITreeHostRequest state = {
        .kind = UITREE_HOST_GET_MINIMENU_STATE,
        .u.get_minimenu_state.out = &menu,
    };

    assert(host);
    if( UITree_Host(host, &visible) != 0 )
        return true;
    if( !UITree_Host(host, &state) || !menu )
        return false;
    return UIMinimenu_AfterimageActive(menu);
}

struct NativeAvailability { bool paint, input; };

/* One native state interpretation feeds paint and input. Structural
 * containers are available even when they draw no pixels. */
static struct NativeAvailability
component_native_availability(struct UITree const* tree, int component, struct UITreeHost const* host)
{
    struct NativeAvailability result = { true, true };
    struct UITreeHostRequest req = { 0 };
    /* null-sentinel: a host-less geometric walk (UITree_HitTest): no host state, all available */
    if( !host )
        return result;
    switch( UITree_CompType(tree, component) )
    {
    case UIELEM_BUILTIN_REDSTONE_TAB:
        req.kind = UITREE_HOST_GET_SELECTED_TAB;
        result.paint = UITree_Host(host, &req) == UITree_CompRedstoneTab(tree, component)->tabno;
        break; /* An unlit tab is still a native tab-selection control. */
    case UIELEM_BUILTIN_SIDEBAR:
        req.kind = UITREE_HOST_GET_SELECTED_TAB;
        result.paint = result.input = UITree_Host(host, &req) == UITree_CompSidebar(tree, component)->tabno;
        break;
    case UIELEM_BUILTIN_CROSS:
        req.kind = UITREE_HOST_GET_CROSS_ACTIVE;
        result.paint = result.input = UITree_Host(host, &req) != 0;
        break;
    case UIELEM_BUILTIN_MINIMENU:
        req.kind = UITREE_HOST_GET_MINIMENU_VISIBLE;
        result.input = UITree_Host(host, &req) != 0;
        result.paint = uitree_host_minimenu_drawn(host);
        break;
    case UIELEM_BUILTIN_MINIMAP:
        req.kind = UITREE_HOST_GET_MINIMAP_HIDDEN;
        result.paint = !UITree_Host(host, &req);
        /* Keep the controller reservation. App applies native WALK permission
         * so disabled modes consume the point without clicking through. */
        break;
    case UIELEM_BUILTIN_COMPASS:
        req.kind = UITREE_HOST_GET_COMPASS_HIDDEN;
        result.paint = result.input = !UITree_Host(host, &req);
        break;
    default: break;
    }
    return result;
}

static bool
node_native_available(struct UITree const* tree, struct UITreeHost const* host,
                      int32_t node, int hovered, bool input)
{
    int guard = 0;
    int32_t const self = node;
    assert(tree);
    if( node < 0 || (uint32_t)node >= tree->component_count ) return false;
    while( node >= 0 && (uint32_t)node < tree->component_count && guard++ < (int)tree->component_count )
    {
        int c = node;
        if( UITree_CompFreed(tree, c) || UITree_CompScreenHidden(tree, c) || (UITree_CompProjectionHidden(tree, c) || UITree_CompWidgetHidden(tree, c)) ||
            !UITree_ComponentVisibleById(tree, c, hovered) ) return false;
        struct NativeAvailability availability = component_native_availability(tree, c, host);
        if( input && node == self ) { if( !availability.input ) return false; }
        else if( !availability.paint || (input && !availability.input) ) return false;
        node = UITree_CompParent(tree, c);
    }
    return node < 0;
}

/*
 * Deliberately a SECOND statement of the conditions above rather than a
 * refactor of `node_native_available` into a shared helper: the two must agree,
 * and the only thing that can prove they do is a test that can break one
 * without breaking the other (ui/test/uitree_test_input_walk.c compares the
 * walks built on each). Fold them together and that proof evaporates.
 */
struct UITreeNativeGate
UITree_NodeNativeGate(struct UITree const* tree, int component, int hovered_component_id,
                      struct UITreeHost const* host)
{
    assert(component >= 0);

    struct NativeAvailability availability = component_native_availability(tree, component, host);
    bool const visible_by_id = UITree_ComponentVisibleById(tree, component, hovered_component_id);
    /* The flag half of node_native_available's loop body, shared by both the
     * self and the ancestor condition. */
    bool const base = !UITree_CompFreed(tree, component) && !UITree_CompScreenHidden(tree, component) &&
                      !UITree_CompProjectionHidden(tree, component) && !UITree_CompWidgetHidden(tree, component) && visible_by_id;
    struct UITreeNativeGate gate;
    gate.self_input = base && availability.input;
    gate.children_input = base && availability.paint && availability.input;
    gate.visible = base && availability.paint;
    gate.hit_visible = visible_by_id && availability.input;
    return gate;
}

bool
UITree_NodeNativeChainPresent(struct UITree const* tree, struct UITreeHost const* host,
                              int32_t node, int hovered_component_id, bool input)
{
    assert(tree);

    int guard = 0;
    while( node >= 0 && (uint32_t)node < tree->component_count &&
           guard++ < (int)tree->component_count )
    {
        int component = node;
        struct UITreeNativeGate gate = UITree_NodeNativeGate(tree, component, hovered_component_id, host);
        if( !(input ? gate.children_input : gate.visible) )
            return false;
        node = UITree_CompParent(tree, component);
    }
    return node < 0;
}

bool
UITree_NodeNativeVisible(struct UITree const* tree, struct UITreeHost const* host,
                         int32_t node, int hovered_component_id)
{
    return node_native_available(tree, host, node, hovered_component_id, false);
}

bool
UITree_NodeNativeInputPresent(struct UITree const* tree, struct UITreeHost const* host, int32_t node)
{
    return node_native_available(tree, host, node, -1, true);
}

bool
UITree_ComponentVisibleHost(
    struct UITree const* tree,
    int component,
    struct UITreeHoverIds const* hover_ids,
    struct UITreeHost const* host)
{
    assert(component >= 0);
    return UITree_ComponentVisibleByHoverIds(tree, component, hover_ids) &&
           component_native_availability(tree, component, host).paint;
}

bool
UITree_ComponentHitTestVisibleHost(struct UITree const* tree, int component,
                                  int hovered_component_id, struct UITreeHost const* host)
{
    assert(component >= 0);
    return UITree_ComponentVisibleById(tree, component, hovered_component_id) &&
           component_native_availability(tree, component, host).input;
}

bool
UITree_ComponentIsActiveHost(
    struct UITreeHost const* host,
    struct UITree const* tree,
    int component)
{
    assert(component >= 0);
    assert(host);

    struct UITreeHostRequest req = {
        .kind = UITREE_HOST_IS_ACTIVE,
        .u.is_active.tree = tree,
        .u.is_active.node = component,
    };

    return UITree_Host(host, &req) != 0;
}

bool
UITree_ComponentShouldEmit(struct UITree const* tree, int component, struct UITreeHost const* host)
{
    assert(component >= 0);
    assert(host);
    if( !component_native_availability(tree, component, host).paint ) return false;
    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_SIDEBAR || UITree_CompType(tree, component) == UIELEM_BUILTIN_CHAT ) return false;
    if( UITree_CompType(tree, component) == UIELEM_RS_LAYER )
        return UITree_ScrollLayerNeedsVertical(tree, component) || UITree_ScrollLayerNeedsHorizontal(tree, component);
    return true;
}

int
UITree_ComponentSpriteRotation(
    struct UITree const* tree,
    int component,
    struct UITreeHost const* host)
{
    assert(component >= 0);

    if( UITree_CompType(tree, component) == UIELEM_BUILTIN_COMPASS || UITree_CompType(tree, component) == UIELEM_BUILTIN_MINIMAP )
    {
        assert(host);
        struct UITreeHostRequest req = { .kind = UITREE_HOST_GET_CAMERA_YAW };
        return UITree_Host(host, &req);
    }

    return 0;
}
