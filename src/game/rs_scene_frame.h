#ifndef SRC_GAME_RS_SCENE_FRAME_H
#define SRC_GAME_RS_SCENE_FRAME_H

/*
 * The scene frame: where a coordinate the server sends lands in the scene the
 * client draws. Every packet that addresses the scene converts its wire
 * coordinates here, and nowhere else (logs/taskq/rebuild-translation-notes.md,
 * class 3: entity info, zone packets, the absolute *_SPECIFIC packets,
 * projectiles, map anims, hint arrows, the camera, the minimap flag, the
 * world-entity origin).
 *
 * Two bases, each the absolute south-west tile of a scene:
 *
 *   logical  the scene the server addresses: the accepted REBUILD's
 *            (RS_RebuildRegion_SceneBase*). A wire-local tile is relative to
 *            it. It moves when the REBUILD packet is executed.
 *   drawn    the scene on screen (World::_base_tile_*). It moves when the
 *            new scene is swapped in or built in place.
 *
 * They differ only between the two -- inside a background rebuild's window --
 * and by D = logical - drawn, a multiple of 8 on each axis. A non-root view
 * (a boat deck) has one frame: both bases are its World's.
 *
 * Two kinds of function:
 *
 *   Arithmetic, exact for any D: WireToAbs, AbsToWire, AbsToDrawn, DrawnToAbs,
 *   WireToDrawn, Delta, InScene. Code that already uses the right base calls
 *   these.
 *
 *   Placement -- what a packet's coordinate becomes in the client's
 *   scene-local terms, and back: PlaceWire, PlaceAbs, PlacedToAbs,
 *   PlacedBase, PlaceWireFine. Their answer depends on `translate`:
 *
 *     translate 0  the client's scene-local frame is taken to be the
 *                  LOGICAL one, as this client has always taken it: an
 *                  absolute coordinate less the logical base, a wire-local
 *                  one as it came. That is the drawn tile whenever D is 0 --
 *                  everywhere a packet is executed today, since the pump
 *                  executes nothing inside a window (app/app_net.c). Every
 *                  frame App_SceneFrame fills says 0.
 *     translate 1  the drawn frame, for any D: abs - drawn, wire + D. The
 *                  next stage turns this on for the window, and has every
 *                  placement in one place to do it.
 *
 *   PlaceAbs(PlacedToAbs(p)) == p and PlacedToAbs(PlaceWire(w)) ==
 *   WireToAbs(w) hold under both, so code that converts in and back out is
 *   right in both.
 *
 *   make -C src test-rs-scene-frame
 */

struct RS_SceneFrame
{
    int logical_x;
    int logical_z;
    int drawn_x;
    int drawn_z;
    /* 0: placements use the logical frame (today). 1: the drawn frame. */
    int translate;
};

void
RS_SceneFrame_Set(
    struct RS_SceneFrame* frame,
    int logical_x,
    int logical_z,
    int drawn_x,
    int drawn_z,
    int translate);

/* D = logical - drawn, per axis. */
int
RS_SceneFrame_DeltaX(struct RS_SceneFrame const* frame);
int
RS_SceneFrame_DeltaZ(struct RS_SceneFrame const* frame);

/* ---- exact arithmetic ---- */

int
RS_SceneFrame_WireToAbsX(
    struct RS_SceneFrame const* frame,
    int wire_x);
int
RS_SceneFrame_WireToAbsZ(
    struct RS_SceneFrame const* frame,
    int wire_z);
int
RS_SceneFrame_AbsToWireX(
    struct RS_SceneFrame const* frame,
    int abs_x);
int
RS_SceneFrame_AbsToWireZ(
    struct RS_SceneFrame const* frame,
    int abs_z);
int
RS_SceneFrame_AbsToDrawnX(
    struct RS_SceneFrame const* frame,
    int abs_x);
int
RS_SceneFrame_AbsToDrawnZ(
    struct RS_SceneFrame const* frame,
    int abs_z);
int
RS_SceneFrame_DrawnToAbsX(
    struct RS_SceneFrame const* frame,
    int drawn_x);
int
RS_SceneFrame_DrawnToAbsZ(
    struct RS_SceneFrame const* frame,
    int drawn_z);
int
RS_SceneFrame_WireToDrawnX(
    struct RS_SceneFrame const* frame,
    int wire_x);
int
RS_SceneFrame_WireToDrawnZ(
    struct RS_SceneFrame const* frame,
    int wire_z);

/* 1 when the scene-local tile (x, z) is inside a scene `size` tiles square. */
int
RS_SceneFrame_InScene(
    int x,
    int z,
    int size);

/* ---- placement (see the header comment for `translate`) ---- */

/* A wire-local tile (zone base + position, a classic camera or flag tile,
 * SET_NPC_UPDATE_ORIGIN, LOCAL_XZLEVEL, a classic exact move). */
int
RS_SceneFrame_PlaceWireX(
    struct RS_SceneFrame const* frame,
    int wire_x);
int
RS_SceneFrame_PlaceWireZ(
    struct RS_SceneFrame const* frame,
    int wire_z);

/* The same in fine units (128 a tile): WORLDENTITY_INFO's spawn position. */
int
RS_SceneFrame_PlaceWireFineX(
    struct RS_SceneFrame const* frame,
    int wire_fine_x);
int
RS_SceneFrame_PlaceWireFineZ(
    struct RS_SceneFrame const* frame,
    int wire_fine_z);

/* An absolute tile (ABS_XZLEVEL, *_SPECIFIC, a projectile's landing tile,
 * a hint arrow's tile). */
int
RS_SceneFrame_PlaceAbsX(
    struct RS_SceneFrame const* frame,
    int abs_x);
int
RS_SceneFrame_PlaceAbsZ(
    struct RS_SceneFrame const* frame,
    int abs_z);

/* A placed tile back to absolute (the drive notes' absolute tiles). */
int
RS_SceneFrame_PlacedToAbsX(
    struct RS_SceneFrame const* frame,
    int placed_x);
int
RS_SceneFrame_PlacedToAbsZ(
    struct RS_SceneFrame const* frame,
    int placed_z);

/* The base an absolute coordinate is placed against: the logical base with
 * translate 0, the drawn one with 1 (for code that takes a base, such as
 * RS_HintArrow_CoordFineX). */
int
RS_SceneFrame_PlacedBaseX(struct RS_SceneFrame const* frame);
int
RS_SceneFrame_PlacedBaseZ(struct RS_SceneFrame const* frame);

#endif
