#ifndef TORIDRAW_SCENE_ZONES_H
#define TORIDRAW_SCENE_ZONES_H

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * THE ZONES OF THE STATIC WORLDS, by version: the root view's, and those of the small
 * worlds drawn inside it (a boat's deck), each view's in its own static pool.
 *
 * A zone is 8 x 8 tiles of the world; a VERSION of it is the elements one build
 * made there, in the order they were made. Two versions of a place are there at
 * once while a new one comes in. Which is made, landed, shown and freed is
 * decided elsewhere (src/worldstream); this does it, and says for an element
 * what is drawn where it stands.
 *
 *     ZoneNew, ZoneElementAdd ...   places only: nothing is drawn of them
 *     (models are mounted)
 *     ZoneLanded                    its elements are final: a renderer that
 *                                   keeps zones is sent view 0's as a zone, any
 *                                   other view's model by model
 *     ZoneShow                      it is drawn, and what stood there is not
 *     ZoneFree                      some elements at a time
 *
 * A NAME says what an element is, whatever the build: the same loc in the same
 * place of its zone, the same tile. Elements of two versions with one name stand
 * for each other (ZonePair). 0: none like it.
 *
 * THE BASE of a view is the south-west tile of its window: scene units are counted
 * from it. A zone's element is placed from the corner of the world, so another base
 * moves none of them; ToriDraw_SceneElementPlace gives an element's place from
 * the base of now.
 *
 * REMOVED by the game, a zone's element is only withdrawn: nothing is drawn of
 * it, and it stays with its zone, which a later build may name still.
 */

/* A version's name; never the same twice in a session's length. */
typedef uint32_t ToriDraw_ZoneId;

#define TORIDRAW_ZONE_ID_NONE 0u

/* Room for `count` elements. */
ToriDraw_ZoneId
ToriDraw_SceneZoneNew(
    struct ToriDraw_Scene* scene,
    int view,
    int zone_x,
    int zone_z,
    int count);

/* `place`: x and z from the zone's south-west corner. Returns the element. */
int
ToriDraw_SceneZoneElementAdd(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    uint32_t name,
    struct ToriDraw_Position const* place);

bool
ToriDraw_SceneZoneIsLive(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone);

/* Elements added, and freed of them none. */
int
ToriDraw_SceneZoneElementCount(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone);

int
ToriDraw_SceneZoneElementAt(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone,
    int at);

uint32_t
ToriDraw_SceneZoneNameAt(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone,
    int at);

/* Each element of `zone` is given the one of `other` with its name: what is drawn
 * for it while `other` stands in (ZoneStandIn). */
void
ToriDraw_SceneZonePair(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    ToriDraw_ZoneId other);

/* Until `zone` is shown, `other` is drawn there: the one it was paired with, or
 * NONE. Constant work. */
void
ToriDraw_SceneZoneStandIn(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    ToriDraw_ZoneId other);

/* Its elements are final. `held`: a tag its renderer still has the same content
 * under (ToriDraw_SceneZoneTag of a version freed since), else 0. */
void
ToriDraw_SceneZoneLanded(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    uint32_t held);

/* What the renderer's events call it; 0 while it was sent none. */
uint32_t
ToriDraw_SceneZoneTag(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone);

/* Drawn from the next picture on, and `instead_of` (or NONE) not. */
void
ToriDraw_SceneZoneShow(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    ToriDraw_ZoneId instead_of);

bool
ToriDraw_SceneZoneShown(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone);

/* The game changed something in it: it is not what a build makes. */
void
ToriDraw_SceneZoneChange(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone);

bool
ToriDraw_SceneZoneChanged(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId zone);

/* Its next `count` elements go; true with the last, and its id is dead. */
bool
ToriDraw_SceneZoneFree(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId zone,
    int count);

/* The view's window from now on: the base, and with view 0's the renderer's zones. */
void
ToriDraw_SceneZonesPresent(
    struct ToriDraw_Scene* scene,
    int view,
    int base_tile_x,
    int base_tile_z,
    int size_tiles);

/*
 * A BUILD IN PLACE: between the two, a model on an element of view 0's static pool
 * is heard of by nobody; the End makes the zones of the window
 * (ToriDraw_SceneSetZoneWindow) of what is in the pool, landed. They are shown at
 * once, unless whoever decides what is shown says so of each
 * (ToriDraw_SceneSetZonesTold). The pool is cleared before.
 */
void
ToriDraw_SceneWorldBegin(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneWorldEnd(struct ToriDraw_Scene* scene);

void
ToriDraw_SceneSetZonesTold(
    struct ToriDraw_Scene* scene,
    bool told);

/* A version of the zone at (zone_x, zone_z), or NONE: for a build in place, of
 * which there is one. Looks at all there are. */
ToriDraw_ZoneId
ToriDraw_SceneZoneAt(
    struct ToriDraw_Scene const* scene,
    int zone_x,
    int zone_z);

/* What is drawn where `element_id` stands: itself, the one that stands in for it,
 * or -1, nothing. */
int
ToriDraw_SceneElementShown(
    struct ToriDraw_Scene* scene,
    int element_id);

/* What a drawn element is drawn for (a pick): itself, or the one it stands in
 * for. */
int
ToriDraw_SceneElementStandsFor(
    struct ToriDraw_Scene* scene,
    int element_id);

/* Its zone is not shown yet. */
bool
ToriDraw_SceneElementWaits(
    struct ToriDraw_Scene* scene,
    int element_id);

/* The version `element_id` belongs to, or NONE. */
ToriDraw_ZoneId
ToriDraw_SceneElementZone(
    struct ToriDraw_Scene* scene,
    int element_id);

/* The base of the view `element` is in. */
static inline struct ToriDraw_ZoneBase
ToriDraw_SceneElementBase(
    struct ToriDraw_Scene const* scene,
    struct ToriDraw_SceneElement const* element)
{
    return scene->zone_base[element->pool / TORIDRAW_SCENE_POOL_VIEW_STRIDE];
}

/* An element's place from the base. */
static inline struct ToriDraw_Position
ToriDraw_SceneElementPlace(
    struct ToriDraw_Scene const* scene,
    struct ToriDraw_SceneElement const* element)
{
    struct ToriDraw_Position place = element->world_position;

    if( element->zone_plus1 )
    {
        struct ToriDraw_ZoneBase const base = ToriDraw_SceneElementBase(scene, element);

        place.x -= base.x;
        place.z -= base.z;
    }
    return place;
}

#endif
