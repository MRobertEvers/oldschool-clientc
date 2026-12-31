#include "interface/client_nodes.h"

#include "interface/interface_internal.h"

#include <assert.h>
#include <string.h>

enum
{
    CROSS_SIZE = 16,
    TAP_SIZE = 64
};

static struct UITreeNodeSpec
make_node_spec(enum UITreeComponentType type)
{
    return (struct UITreeNodeSpec){
        .type = type,
        .component_id = -1,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
    };
}

void
Interface_AddClickMarkNode(
    struct Interface* ui,
    bool by_finger)
{
    struct UITreeNodeSpec mark =
        make_node_spec(by_finger ? UIELEM_BUILTIN_INKWELL : UIELEM_BUILTIN_CROSS);

    assert(ui);
    mark.width = mark.height = by_finger ? TAP_SIZE : CROSS_SIZE;
    if( by_finger )
    {
        mark.u.inkwell.scene_id = mark.u.inkwell.style = -1;
        mark.u.inkwell.walk_color = mark.u.inkwell.interact_color = -1;
    }
    else
        mark.u.sprite.scene_id = -1;
    (void)UITree_Push(ui->tree, -1, &mark);
}

void
Interface_AddSettingsPickersNode(struct Interface* ui)
{
    struct UITreeNodeSpec windows = make_node_spec(UIELEM_BUILTIN_DEBUG_OVERLAY);

    assert(ui);
    memset(&windows.u.debug_overlay, -1, sizeof(windows.u.debug_overlay)); /* no font, no picture */
    (void)UITree_Push(ui->tree, -1, &windows);
}

void
Interface_AddMenuNode(
    struct Interface* ui,
    int font)
{
    struct UITreeNodeSpec menu = make_node_spec(UIELEM_BUILTIN_MINIMENU);

    assert(ui);
    menu.u.minimenu.font_id = font;
    (void)UITree_Push(ui->tree, -1, &menu);
}

void
Interface_SetSettingsPickersFonts(
    struct Interface* ui,
    struct SettingsPickersFonts fonts)
{
    assert(ui);
    UITree_DebugOverlaySetFontIds(ui->tree, fonts.small, fonts.menu, fonts.body);
}

struct SettingsPickersFonts
Interface_GetSettingsPickersFonts(struct Interface const* ui)
{
    struct UITreeDebugOverlayConfig const* windows;

    assert(ui);
    assert(ui->tree->debug_overlays.count > 0);
    windows = UITree_DebugOverlay(ui->tree, ui->tree->debug_overlays.slots[0]);
    return (struct SettingsPickersFonts){ .small = windows->font_id_small,
                                          .menu = windows->font_id_menu,
                                          .body = windows->font_id_body };
}
