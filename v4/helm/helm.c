#include "helm/helm.h"

#include "game/sailing_navigation.h"
#include "render/torirs_world_projection.h"
#include "toridraw.h"
#include "toridraw_math.h"
#include "varp/varp_manager.h"
#include "world/wev.h"
#include "world/worldview.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>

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
Helm_Reset(
    struct Helm* h,
    struct RevConfigRefs const* refs)
{
    assert(h);
    RS_SailingHud_Reset(&h->chosen, refs);
    h->pointed = -1;
}

/* An older cache has no such varbit. */
static int
varbit(
    struct VarPManager const* varps,
    int id)
{
    return id >= 0 && id < varps->varbit_count ? VarPManager_GetVarbit(varps, id) : 0;
}

/* The boat he is on. NULL: he is on none, or on one that another one carries. */
static struct Wev const*
own_boat(struct Wevs* boats)
{
    int const aboard = Wevs_AboardView(boats);
    struct Wev const* const boat = aboard != WORLDVIEW_ROOT ? Wevs_Get(boats, aboard) : NULL;

    return boat && boat->parent_view_id == WORLDVIEW_ROOT ? boat : NULL;
}

bool
Helm_IsHeld(
    struct Helm const* h,
    struct VarPManager const* varps)
{
    assert(h);
    assert(varps);
    return varbit(varps, h->chosen.ids.at_helm_varbit) != 0;
}

bool
Helm_CanSteer(
    struct Helm const* h,
    struct VarPManager const* varps,
    struct Wevs* boats)
{
    struct RS_SailingHudIds const* const ids = &h->chosen.ids;

    assert(h);
    assert(boats);
    if( !own_boat(boats) )
        return false;
    if( Helm_IsHeld(h, varps) )
        return true;
    if( varbit(varps, ids->captain_role_varbit) != ROLE_CAPTAIN )
        return false;
    for( int i = 0; i < RS_SAILING_HUD_CREW_SLOTS; i++ )
    {
        int const duty = varbit(varps, ids->crew_duty_varbit[i]);

        if( (duty == DUTY_HELM || duty == DUTY_HELM_TOO) &&
            varbit(varps, ids->crew_roster_varbit[i]) > 0 )
            return true;
    }
    return false;
}

bool
Helm_FindHeading(
    struct Wevs* boats,
    struct HelmView const* view,
    int x,
    int y,
    int* heading)
{
    struct Wev const* boat;
    double at_x;
    double at_z;

    assert(boats);
    assert(view);
    assert(heading);
    boat = own_boat(boats);
    assert(boat);
    if( !ToriRS_WorldUnprojectPlane(
            view->camera,
            view->eye,
            view->x,
            view->y,
            view->width,
            view->height,
            x,
            y,
            boat->y,
            &at_x,
            &at_z) )
        return false;
    at_x -= boat->x - view->corner_x;
    at_z -= boat->z - view->corner_z;
    if( fabs(at_x) < 0.001 && fabs(at_z) < 0.001 )
        return false;
    *heading = SailingNavigation_Heading(at_x, at_z);
    return true;
}

void
Helm_Choose(
    struct Helm* h,
    int heading,
    uint64_t step)
{
    assert(h);
    RS_SailingHud_Select(&h->chosen, heading, step);
}

bool
Helm_PointAt(
    struct Helm* h,
    int heading)
{
    bool const is_other = heading != h->pointed;

    assert(h);
    h->pointed = heading;
    return is_other;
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

int
Helm_ListArrows(
    struct Helm const* h,
    struct VarPManager const* varps,
    struct Wevs* boats,
    struct ToriDraw_Camera const* camera,
    int view_height,
    uint64_t step,
    struct HelmArrow arrows[RS_SAILING_HUD_ARROWS])
{
    int const chosen = RS_SailingHud_SelectedHeading(&h->chosen, step);
    int headings[RS_SAILING_HUD_ARROWS];
    struct Wev const* boat;
    int distance;
    int count = 0;

    assert(h);
    assert(camera);
    assert(arrows);
    if( (chosen < 0 && h->pointed < 0) || !Helm_CanSteer(h, varps, boats) )
        return 0;
    boat = own_boat(boats);
    distance = arrow_distance(camera, view_height);
    headings[RS_SAILING_HUD_ARROW_HOVER] = h->pointed != chosen ? h->pointed : -1;
    headings[RS_SAILING_HUD_ARROW_SELECTED] = chosen;
    for( int which = 0; which < RS_SAILING_HUD_ARROWS; which++ )
    {
        int const angle = headings[which] * 128;

        if( headings[which] < 0 || h->chosen.ids.arrow_model[which] < 0 )
            continue;
        arrows[count++] = (struct HelmArrow){
            .which = which,
            .model = h->chosen.ids.arrow_model[which],
            .x = boat->x - (int)((int64_t)ToriDraw_Sin(angle) * distance / 65536),
            .y = boat->y - ARROW_OVER_WATER,
            .z = boat->z - (int)((int64_t)ToriDraw_Cos(angle) * distance / 65536),
            .yaw = angle,
            .level = boat->parent_level,
        };
    }
    return count;
}
