/* The helm (boats_part.h): v3's rules, app_wev.c. */
#include "game/boats_part.h"
#include "game/core.h"
#include "game/paint_part.h"
#include "game/sailing_navigation.h"
#include "net/net.h"
#include "net/net_out.h"
#include "painter/world_painter.h"
#include "render/torirs_world_projection.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "toridraw_math.h"
#include "world/game_world.h"

#include <assert.h>
#include <math.h>

enum
{
    ROLE_CAPTAIN = 10,
    /* What one of the crew may be set to do. */
    DUTY_HELM = 3,
    DUTY_HELM_TOO = 4,
    ARROW_NEAREST = 512, /* four tiles from the boat */
    ARROW_OVER_WATER = 8
};

void
GameCore_OpenSailing(struct GameCore* core)
{
    RS_SailingHud_Reset(&core->boats.helm, &core->revision->refs);
    core->boats.pointed_heading = -1;
}

/* An older cache has no such varbit. */
static int
varbit(
    struct GameCore* core,
    int id)
{
    return id >= 0 && id < core->varps.varbit_count ? VarPManager_GetVarbit(&core->varps, id) : 0;
}

/* The boat he is on. NULL: he is on none, or on one that another one carries. */
static struct Wev const*
own_boat(struct GameCore* core)
{
    struct Wevs* const boats = &core->world->boats;
    int const aboard = Wevs_AboardView(boats);
    struct Wev const* const boat = aboard != WORLDVIEW_ROOT ? Wevs_Get(boats, aboard) : NULL;

    return boat && boat->parent_view_id == WORLDVIEW_ROOT ? boat : NULL;
}

bool
GameCore_IsAtHelm(struct GameCore* core)
{
    return varbit(core, core->boats.helm.ids.at_helm_varbit) != 0;
}

bool
GameCore_CanSteer(struct GameCore* core)
{
    struct RS_SailingHudIds const* const ids = &core->boats.helm.ids;

    if( !own_boat(core) )
        return false;
    if( GameCore_IsAtHelm(core) )
        return true;
    if( varbit(core, ids->captain_role_varbit) != ROLE_CAPTAIN )
        return false;
    for( int i = 0; i < RS_SAILING_HUD_CREW_SLOTS; i++ )
    {
        int const duty = varbit(core, ids->crew_duty_varbit[i]);

        if( (duty == DUTY_HELM || duty == DUTY_HELM_TOO) &&
            varbit(core, ids->crew_roster_varbit[i]) > 0 )
            return true;
    }
    return false;
}

bool
GameCore_HeadingAt(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct World const* const map = core->world->root;
    struct WorldPictureCamera eye;
    struct Wev const* boat;
    double at_x;
    double at_z;

    if( view->kind != UITREE_EMIT_WORLD || !GameCore_CanSteer(core) )
        return false;
    boat = own_boat(core);
    eye = GameCore_PictureCamera(core);
    if( !ToriRS_WorldUnprojectPlane(
            &eye.camera,
            &eye.pos,
            view->x,
            view->y,
            view->w,
            view->h,
            x,
            y,
            boat->y,
            &at_x,
            &at_z) )
        return false;
    at_x -= boat->x - map->_base_tile_x * 128;
    at_z -= boat->z - map->_base_tile_z * 128;
    if( fabs(at_x) < 0.001 && fabs(at_z) < 0.001 )
        return false;
    *out_heading = SailingNavigation_Heading(at_x, at_z);
    return true;
}

void
GameCore_SetHeading(
    struct GameCore* core,
    int heading)
{
    if( !GameCore_CanSteer(core) )
        return;
    SESSION_SEND(
        core->session, net_out_set_heading(net->rev, net->random_out, buf, sizeof(buf), heading));
    RS_SailingHud_Select(&core->boats.helm, heading, core->steps);
    core->seen_changed = true;
}

/* So far from the boat that it is as far from the middle of the picture, however near the eye
 * is. */
static int
arrow_distance(
    struct ToriDraw_Camera const* camera,
    int height)
{
    int const own = camera->projection_mode == TORIDRAW_PROJECTION_MODE_FOV
                        ? toridraw_projection_scale_from_fov(camera->fov_rpi2048)
                        : camera->projection_scale;
    int const scale = own > 0 ? own : TORIDRAW_PROJECTION_SCALE_DEFAULT;
    int const distance = height > 0 ? (int)(1400.0 - scale * 4.0 * 334.0 / height) : ARROW_NEAREST;

    return distance > ARROW_NEAREST ? distance : ARROW_NEAREST;
}

static void
put_arrow(
    struct GameCore* core,
    struct WorldPainterView* view,
    int which,
    int heading)
{
    struct World const* const map = core->world->root;
    struct Wev const* const boat = own_boat(core);
    int const model = core->boats.helm.ids.arrow_model[which];
    int const distance = arrow_distance(&view->eye.camera, view->height);
    int const angle = heading * 128;
    int const x = boat->x - (int)((int64_t)ToriDraw_Sin(angle) * distance / 65536);
    int const z = boat->z - (int)((int64_t)ToriDraw_Cos(angle) * distance / 65536);
    int* const entity = &core->boats.arrows[which];
    struct WorldLook* look = *entity ? Looks_Find(&core->world->looks, *entity) : NULL;

    if( model < 0 )
        return;
    if( !look )
    {
        *entity = GameWorld_NewId(core->world);
        GameCore_SetLook(core, *entity, Scene_Lock(core->scene, SCENE_MODEL, model));
        look = Looks_Find(&core->world->looks, *entity);
    }
    look->x = x;
    look->y = boat->y - ARROW_OVER_WATER;
    look->z = z;
    look->yaw = angle;
    view->arrows[view->arrow_count++] =
        (struct WorldPainterArrow){ .entity = *entity,
                                    .x = x - map->_base_tile_x * 128,
                                    .z = z - map->_base_tile_z * 128,
                                    .level = boat->parent_level };
}

void
GameCore_PutArrows(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    int const chosen = RS_SailingHud_SelectedHeading(&core->boats.helm, core->steps);
    int const pointed = core->boats.pointed_heading;

    if( (chosen < 0 && pointed < 0) || !GameCore_CanSteer(core) )
        return;
    if( pointed >= 0 && pointed != chosen )
        put_arrow(core, view, RS_SAILING_HUD_ARROW_HOVER, pointed);
    if( chosen >= 0 )
        put_arrow(core, view, RS_SAILING_HUD_ARROW_SELECTED, chosen);
}
