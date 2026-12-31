#include "interface/component_values.h"

#include "interface/interface_internal.h"

#include <assert.h>

void
Interface_SetText(
    struct Interface* ui,
    int32_t node,
    char const* text)
{
    assert(ui);
    assert(text);
    (void)UITree_SetTextAt(ui->tree, node, text);
}

char const*
Interface_GetText(
    struct Interface const* ui,
    int32_t node)
{
    char const* text;

    assert(ui);
    assert(node >= 0);
    text = UITree_CompType(ui->tree, node) == UIELEM_RS_TEXT
               ? UITree_CompRsText(ui->tree, node)->text
               : UITree_CompDataText(ui->tree, node);
    return text ? text : "";
}

bool
Interface_SetHidden(
    struct Interface* ui,
    int32_t node,
    bool hidden)
{
    bool const was = UITree_CompHide(ui->tree, node);

    (void)UITree_SetHideAt(ui->tree, node, hidden);
    return was && !hidden;
}

void
Interface_SetColour(
    struct Interface* ui,
    int32_t node,
    int rgb)
{
    assert(ui);
    (void)UITree_SetColourAt(ui->tree, node, rgb);
}

void
Interface_SetPosition(
    struct Interface* ui,
    int32_t node,
    int x,
    int y)
{
    assert(ui);
    (void)UITree_SetPositionAt(ui->tree, node, x, y);
}

void
Interface_SetScroll(
    struct Interface* ui,
    int32_t node,
    int x,
    int y)
{
    assert(ui);
    (void)UITree_SetScrollPosAt(ui->tree, node, x, y);
}

void
Interface_SetSprite(
    struct Interface* ui,
    int32_t node,
    int sprite)
{
    assert(ui);
    (void)UITree_SetGraphicAt(ui->tree, node, sprite, 0);
}

void
Interface_SetFont(
    struct Interface* ui,
    int32_t node,
    int font)
{
    assert(ui);
    (void)UITree_ApplyTextFont(ui->tree, UITree_CompComponentId(ui->tree, node), font);
}

/* ---- an item ---- */

void
Interface_SetItem(
    struct Interface* ui,
    int32_t node,
    int obj,
    int count,
    int icon,
    int number_mode)
{
    assert(ui);
    assert(node >= 0);
    ItemCovers_RemoveNode(ui, node);
    (void)UITree_SetObjectAt(ui->tree, node, obj, count, icon, 0, number_mode);
}

void
Interface_ClearItems(
    struct Interface* ui,
    int32_t node)
{
    struct UITree const* const tree = ui->tree;

    /* v3's: obj 0. */
    Interface_SetItem(ui, node, 0, 0, -1, UITree_CompItemNumMode(tree, node));
    for( int32_t in = UITree_CompFirstChild(tree, node); in >= 0;
         in = UITree_CompNextSibling(tree, in) )
        Interface_ClearItems(ui, in);
}

/* ---- a model ---- */

void
Interface_SetModel(
    struct Interface* ui,
    int32_t node,
    int model)
{
    assert(ui);
    (void)UITree_SetModelAt(ui->tree, node, model);
}

int
Interface_GetModel(
    struct Interface const* ui,
    int32_t node)
{
    assert(ui);
    return UITree_CompType(ui->tree, node) == UIELEM_RS_MODEL
               ? UITree_CompRsModel(ui->tree, node)->gamecache_model_id
               : -1;
}

void
Interface_SetPose(
    struct Interface* ui,
    int32_t node,
    struct InterfacePose const* pose)
{
    assert(ui);
    assert(pose);
    (void)UITree_SetModelPoseAt(
        ui->tree, node, pose->x, pose->y, pose->pitch, pose->yaw, pose->roll, pose->zoom);
}

void
Interface_SetModelAngle(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw)
{
    struct UITreeArmRsModel const* const model = UITree_CompRsModel(ui->tree, node);

    (void)UITree_SetModelPoseAt(ui->tree, node, model->x_offset, model->y_offset, pitch, yaw, 0, 0);
}

void
Interface_SetModelAngleAndZoom(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw,
    int zoom)
{
    assert(ui);
    (void)UITree_ApplyModelAngle(
        ui->tree, UITree_CompComponentId(ui->tree, node), pitch, yaw, zoom);
}

void
Interface_SetModelRotateSpeed(
    struct Interface* ui,
    int32_t node,
    int pitch_speed,
    int yaw_speed)
{
    assert(ui);
    (void)UITree_ApplyModelRotateSpeed(
        ui->tree, UITree_CompComponentId(ui->tree, node), pitch_speed, yaw_speed);
}

void
Interface_SetAnimation(
    struct Interface* ui,
    int32_t node,
    int sequence)
{
    assert(ui);
    (void)UITree_ApplyModelAnim(ui->tree, UITree_CompComponentId(ui->tree, node), sequence);
}

void
Interface_SetAnimationFrame(
    struct Interface* ui,
    int32_t node,
    int sequence,
    int frame)
{
    assert(ui);
    (void)UITree_SetModelAnimationAt(ui->tree, node, sequence, frame, 0, 1);
}

bool
Interface_NextPlayerModel(
    struct Interface const* ui,
    int* at,
    struct InterfacePlayerModel* figure)
{
    struct UITree const* const tree = ui->tree;

    assert(at);
    assert(figure);
    while( *at < tree->client_code.count )
    {
        int32_t const node = tree->client_code.slots[(*at)++];
        int const code = UITree_CompClientCode(tree, node);

        if( UITree_CompType(tree, node) != UIELEM_RS_MODEL ||
            (code != UITREE_CLIENT_CODE_DESIGN_PREVIEW &&
             code != UITREE_CLIENT_CODE_LOCAL_PLAYER_MODEL) )
            continue;
        *figure = (struct InterfacePlayerModel){
            .node = node,
            .group = UITree_CompComponentId(tree, node) >> 16,
            .follows_player = code == UITREE_CLIENT_CODE_LOCAL_PLAYER_MODEL,
            .model = UITree_CompRsModel(tree, node)->gamecache_model_id,
            .animation = UITree_CompRsModel(tree, node)->anim_seq_id,
        };
        return true;
    }
    return false;
}

/* ---- "Please wait..." ---- */

void
Interface_SetPausePending(
    struct Interface* ui,
    int component)
{
    assert(ui);
    UITree_SetPausePending(ui->tree, component);
}

bool
Interface_IsPausePending(struct Interface const* ui)
{
    assert(ui);
    return UITree_PausePendingActive(ui->tree);
}
