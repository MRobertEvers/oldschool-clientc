/* The server's camera, its words on the map, where the hint arrow points, and its rules for the
 * menu. */
#include "game/core.h"
#include "game/paint.h"
#include "game/rs_scene_frame.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/revpacket.h"
#include "revision/revision.h"
#include "ui/uitree_host.h"
#include "world/entities.h"
#include "world/ground.h"

#include <assert.h>
#include <math.h>

/* ---- where ---- */

/* A tile of the map in use, and the ground at its middle. The camera moves with the map when
 * another comes. */
struct CameraTile
{
    int x;
    int z;
    int ground_height;
};

static int
tile_center(int tile)
{
    return tile * 128 + 64;
}

static int
get_ground_height(
    struct GameCore* core,
    int x,
    int z)
{
    if( !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return 0;
    return Ground_GetHeight(
        GameWorld_GetRootMap(core->world), x, z, GameWorld_GetPlayerLevel(core->world));
}

/* `absolute`: else it counts from the map that the server speaks of. */
static struct CameraTile
to_map_tile(
    struct GameCore* core,
    bool absolute,
    int x,
    int z)
{
    struct RS_SceneFrame frame;
    struct CameraTile at;

    GameWorld_FillSceneFrame(core->world, WORLDVIEW_ROOT, &frame);
    at.x = absolute ? RS_SceneFrame_AbsToDrawnX(&frame, x) : RS_SceneFrame_WireToDrawnX(&frame, x);
    at.z = absolute ? RS_SceneFrame_AbsToDrawnZ(&frame, z) : RS_SceneFrame_WireToDrawnZ(&frame, z);
    at.ground_height = get_ground_height(core, tile_center(at.x), tile_center(at.z));
    return at;
}

/* ---- the camera ---- */

/* Where to, and how. */
struct CameraMovement
{
    int height;
    bool relative; /* `height`: to where it is now */
    int cycles;
    int easing;
};

static void
start_camera_move(
    struct GameCore* core,
    struct CameraTile at,
    struct CameraMovement how,
    bool ignores_ground)
{
    struct GameCamera* const camera = &core->camera;
    int from;
    int to;

    /* A height over the ground, so that the way follows it; or a y. */
    if( ignores_ground )
    {
        from = camera->eye.y;
        to = (how.relative ? from : at.ground_height) - how.height;
    }
    else
    {
        from = get_ground_height(core, camera->eye.x, camera->eye.z) - camera->eye.y;
        to = CamScript_MoveHeightFor(&camera->server, how.height, how.relative);
    }
    CamScript_MoveCycles(
        &camera->server,
        camera->eye.x,
        camera->eye.z,
        from,
        tile_center(at.x),
        tile_center(at.z),
        to,
        ignores_ground,
        GameWorld_GetRootMap(core->world)->cycle,
        how.cycles,
        how.easing);
}

static void
start_camera_turn_to_tile(
    struct GameCore* core,
    struct CameraTile at,
    struct CameraMovement how)
{
    struct GameCamera* const camera = &core->camera;
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);
    int const up = CamScript_LookHeightFor(&camera->server, how.height, how.relative);
    double const dx = tile_center(at.x) - camera->eye.x;
    double const dz = tile_center(at.z) - camera->eye.z;
    double const dy = at.ground_height - up - camera->eye.y;
    int const pitch = (int)(atan2(dy, (double)(int)sqrt(dx * dx + dz * dz)) * 325.949) & 0x7ff;

    CamScript_RotateCycles(
        &camera->server,
        camera->steady.pitch,
        WorldCameraLimits_ClampPitch(&limits, pitch),
        camera->steady.yaw,
        (int)(atan2(dx, dz) * -325.949) & 0x7ff,
        up,
        GameWorld_GetRootMap(core->world)->cycle,
        how.cycles,
        how.easing);
}

/* `by`: else to. An axis that is to turn by 0, or to less than 0, goes on with what it does. */
static void
start_camera_rotation(
    struct GameCore* core,
    struct PktCamRotate const* p,
    bool by)
{
    struct CamScript* const server = &core->camera.server;
    struct ToriDraw_Camera const* const still = &core->camera.steady;
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);
    int const cycle = GameWorld_GetRootMap(core->world)->cycle;

    if( by && p->yaw != 0 )
        CamScript_StartYaw(server, still->yaw, still->yaw + p->yaw, cycle, p->cycles, p->easing);
    if( !by && p->yaw >= 0 )
        CamScript_StartYawShortWay(server, still->yaw, p->yaw & 0x7ff, cycle, p->cycles, p->easing);
    if( by ? p->pitch != 0 : p->pitch >= 0 )
        CamScript_StartPitch(
            server,
            still->pitch,
            WorldCameraLimits_ClampPitch(&limits, by ? still->pitch + p->pitch : p->pitch),
            cycle,
            p->cycles,
            p->easing);
    CamScript_RotateBegun(server);
}

static bool
handle_timed_camera_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktCamMoveToCycles const* const move = &packet->_cam_moveto_cycles;
    struct PktCamMoveToArc const* const arc = &packet->_cam_moveto_arc;
    struct PktCamRotateToCoordinate const* const turn = &packet->_cam_rotateto_coordinate;
    struct PktCamLookAtCycles const* const look = &packet->_cam_lookat_cycles;
    struct CamScript* const server = &core->camera.server;
    struct CameraTile at;

    switch( packet->packet_type )
    {
    case PKT_NAME_CAM_MOVETO_CYCLES:
        start_camera_move(
            core,
            to_map_tile(core, move->absolute, move->x, move->z),
            (struct CameraMovement){
                move->height, move->height_relative, move->cycles, move->easing },
            move->ignore_terrain);
        return true;
    case PKT_NAME_CAM_MOVETO_ARC: /* not straight, but through the middle of a tile */
        start_camera_move(
            core,
            to_map_tile(core, arc->absolute, arc->x, arc->z),
            (struct CameraMovement){ arc->height, arc->height_relative, arc->cycles, arc->easing },
            arc->ignore_terrain);
        at = to_map_tile(core, arc->absolute, arc->via_x, arc->via_z);
        CamScript_MoveArc(server, tile_center(at.x), tile_center(at.z));
        return true;
    case PKT_NAME_CAM_ROTATETO_COORDINATE:
        start_camera_turn_to_tile(
            core,
            to_map_tile(core, turn->absolute, turn->x, turn->z),
            (struct CameraMovement){
                turn->height, turn->height_relative, turn->cycles, turn->easing });
        return true;
    case PKT_NAME_CAM_LOOKAT_CYCLES:
        at = to_map_tile(core, true, look->x, look->z);
        CamScript_LookCycles(
            server,
            at.x,
            at.z,
            look->height,
            look->height_relative,
            GameWorld_GetRootMap(core->world)->cycle,
            look->cycles,
            look->easing);
        return true;
    case PKT_NAME_CAM_ROTATEBY:
        start_camera_rotation(core, &packet->_cam_rotate, true);
        return true;
    case PKT_NAME_CAM_ROTATETO:
        start_camera_rotation(core, &packet->_cam_rotate, false);
        return true;
    default:
        return false;
    }
}

static bool
handle_camera_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktCamMoveTo const* const move = &packet->_cam_moveto;
    struct PktCamLookAt const* const look = &packet->_cam_lookat;
    struct PktCamShake const* const shake = &packet->_cam_shake;
    struct GameCamera* const camera = &core->camera;
    struct CamScript* const script = &camera->server;
    struct WorldCameraLimits limits;
    struct CameraTile at;

    switch( packet->packet_type )
    {
    case PKT_NAME_CAM_MOVETO:
        at = to_map_tile(core, move->absolute, move->local_x, move->local_z);
        if( CamScript_MoveTo(script, at.x, at.z, move->height, move->rate, move->rate2) )
            camera->eye = (struct ToriDraw_Position){ .x = tile_center(at.x),
                                                      .y = at.ground_height - move->height,
                                                      .z = tile_center(at.z) };
        return true;
    case PKT_NAME_CAM_LOOKAT:
        at = to_map_tile(core, look->absolute, look->local_x, look->local_z);
        limits = GameCore_GetCameraLimits(core);
        if( CamScript_LookAt(script, at.x, at.z, look->height, look->rate, look->rate2) )
            GameCamera_LookAt(
                camera,
                &limits,
                tile_center(at.x),
                at.ground_height - look->height,
                tile_center(at.z));
        return true;
    case PKT_NAME_CAM_SHAKE:
        /* The server's word: an axis that there is not does not shake. */
        if( shake->axis >= 0 && shake->axis < CAM_SCRIPT_SHAKE_AXES )
            CamScript_Shake(script, shake->axis, shake->amplitude, shake->frequency, shake->speed);
        return true;
    case PKT_NAME_CAM_RESET:
        CamScript_Reset(script);
        return true;
    case PKT_NAME_CAM_SMOOTHRESET:
        (void)CamScript_SmoothReset(script);
        return true;
    case PKT_NAME_CAM_TARGET:
        (void)CamScript_SetTarget(script, packet->_cam_target.type, packet->_cam_target.index);
        return true;
    case PKT_NAME_CAM_UNLOCK:
        (void)CamScript_SetUnlock(script, packet->_cam_unlock.unlock);
        return true;
    case PKT_NAME_CAM_MODE:
        CamScript_SetMode(script, packet->_int_value.value);
        return true;
    case PKT_NAME_ZBUF:
        core->has_depth_test = packet->_zbuf.enabled != 0;
        core->picture_dirty = true;
        return true;
    case PKT_NAME_CAM_SKYBOX:
        GameCore_SetSky(core, packet->_int_value.value);
        return true;
    case PKT_NAME_OCULUS_SYNC:
        CamScript_OculusSync(script, packet->_int_value.value);
        return true;
    default:
        return handle_timed_camera_packet(core, packet);
    }
}

/* ---- the menu's rules: read when it opens ---- */

/* Of a view of the world, or (-2) of all that have none of their own. A boat that is not here yet
 * takes them as it comes. */
static void
set_interaction_modes(
    struct GameCore* core,
    struct PktInteractionMode const* p,
    bool reset)
{
    struct RS_InteractionMode* const modes = &core->interaction_modes;
    int const world = (int16_t)p->world_id;
    int view;

    if( !reset &&
        (p->tile_mode < 0 || p->tile_mode > 2 || p->entity_mode < 0 || p->entity_mode > 3) )
    {
        TORIRS_LOG(
            "packet: interaction modes %d/%d, which there are not\n", p->tile_mode, p->entity_mode);
        return;
    }
    if( world == -2 )
    {
        if( !reset )
            RS_InteractionMode_SetDefaults(modes, p->tile_mode, p->entity_mode);
        return;
    }
    /* From revision 237 on 0 is the big map; before, -1. */
    view = WorldviewRegistry_SlotForWire(
        &core->world->views,
        world == 0 && core->protocol->number >= 237 ? WORLDVIEW_WIRE_ROOT : world);
    if( view == WORLDVIEW_SLOT_NONE && reset )
        RS_InteractionMode_ForgetHeld(modes, world);
    else if( view == WORLDVIEW_SLOT_NONE )
        (void)RS_InteractionMode_Hold(modes, world, p->tile_mode, p->entity_mode);
    else if( reset )
        RS_InteractionMode_ResetView(modes, view);
    else
        RS_InteractionMode_SetView(modes, view, p->tile_mode, p->entity_mode);
}

/* ---- all ---- */

static void
set_map_flag(
    struct GameCore* core,
    struct PktSetMapFlag const* p)
{
    struct CameraTile const at = to_map_tile(core, p->absolute, p->x, p->z);
    int x;
    int z;
    int const deck =
        p->absolute ? WorldviewRegistry_HomeViewForAbsTile(&core->world->views, p->x, p->z, &x, &z)
                    : WORLDVIEW_ROOT;

    if( p->clear )
        GameCore_SetMapFlag(core, WORLDVIEW_ROOT, -1, -1);
    else if( deck != WORLDVIEW_ROOT )
        GameCore_SetMapFlag(core, deck, x, z);
    else
        GameCore_SetMapFlag(core, WORLDVIEW_ROOT, at.x, at.z);
}

bool
GameCore_HandleCameraPacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktHintArrow const* const hint = &packet->_hint_arrow;

    assert(core);
    assert(packet);
    switch( packet->packet_type )
    {
    case PKT_NAME_MINIMAP_TOGGLE:
        if( MinimapView_SetToggleState(&core->minimap.view, packet->_minimap_toggle.state) )
            UITree_HostInputsChanged(
                &core->tree_host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD));
        return true;
    case PKT_NAME_SET_HEATMAP_ENABLED:
        WorldMap_SetHeatmapOn(&core->world_map, packet->_int_value.value != 0);
        return true;
    case PKT_NAME_UNSET_MAP_FLAG:
        set_map_flag(core, &packet->_set_map_flag);
        return true;
    case PKT_NAME_HINT_ARROW:
        RS_HintArrow_Set(&core->overlays.hint, hint->type, hint->id, hint->z, hint->height);
        return true;
    case PKT_NAME_SET_INTERACTION_MODE:
    case PKT_NAME_RESET_INTERACTION_MODE:
        set_interaction_modes(
            core,
            &packet->_interaction_mode,
            packet->packet_type == PKT_NAME_RESET_INTERACTION_MODE);
        return true;
    case PKT_NAME_HIDENPCOPS:
        core->hidden_ops.npc = packet->_hide_ops.hidden != 0;
        return true;
    case PKT_NAME_HIDELOCOPS:
        core->hidden_ops.loc = packet->_hide_ops.hidden != 0;
        return true;
    case PKT_NAME_HIDEOBJOPS:
        core->hidden_ops.obj = packet->_hide_ops.hidden != 0;
        return true;
    default:
        return handle_camera_packet(core, packet);
    }
}
