#include "rs_scene_frame.h"

#include <assert.h>

void
RS_SceneFrame_Set(
    struct RS_SceneFrame* frame,
    int logical_x,
    int logical_z,
    int drawn_x,
    int drawn_z,
    int translate)
{
    assert(frame);
    assert(translate == 0 || translate == 1);
    frame->logical_x = logical_x;
    frame->logical_z = logical_z;
    frame->drawn_x = drawn_x;
    frame->drawn_z = drawn_z;
    frame->translate = translate;
}

int
RS_SceneFrame_DeltaX(struct RS_SceneFrame const* frame)
{
    assert(frame);
    return frame->logical_x - frame->drawn_x;
}

int
RS_SceneFrame_DeltaZ(struct RS_SceneFrame const* frame)
{
    assert(frame);
    return frame->logical_z - frame->drawn_z;
}

int
RS_SceneFrame_WireToAbsX(
    struct RS_SceneFrame const* frame,
    int wire_x)
{
    assert(frame);
    return wire_x + frame->logical_x;
}

int
RS_SceneFrame_WireToAbsZ(
    struct RS_SceneFrame const* frame,
    int wire_z)
{
    assert(frame);
    return wire_z + frame->logical_z;
}

int
RS_SceneFrame_AbsToWireX(
    struct RS_SceneFrame const* frame,
    int abs_x)
{
    assert(frame);
    return abs_x - frame->logical_x;
}

int
RS_SceneFrame_AbsToWireZ(
    struct RS_SceneFrame const* frame,
    int abs_z)
{
    assert(frame);
    return abs_z - frame->logical_z;
}

int
RS_SceneFrame_AbsToDrawnX(
    struct RS_SceneFrame const* frame,
    int abs_x)
{
    assert(frame);
    return abs_x - frame->drawn_x;
}

int
RS_SceneFrame_AbsToDrawnZ(
    struct RS_SceneFrame const* frame,
    int abs_z)
{
    assert(frame);
    return abs_z - frame->drawn_z;
}

int
RS_SceneFrame_DrawnToAbsX(
    struct RS_SceneFrame const* frame,
    int drawn_x)
{
    assert(frame);
    return drawn_x + frame->drawn_x;
}

int
RS_SceneFrame_DrawnToAbsZ(
    struct RS_SceneFrame const* frame,
    int drawn_z)
{
    assert(frame);
    return drawn_z + frame->drawn_z;
}

int
RS_SceneFrame_WireToDrawnX(
    struct RS_SceneFrame const* frame,
    int wire_x)
{
    return wire_x + RS_SceneFrame_DeltaX(frame);
}

int
RS_SceneFrame_WireToDrawnZ(
    struct RS_SceneFrame const* frame,
    int wire_z)
{
    return wire_z + RS_SceneFrame_DeltaZ(frame);
}

int
RS_SceneFrame_InScene(
    int x,
    int z,
    int size)
{
    assert(size > 0);
    return x >= 0 && z >= 0 && x < size && z < size;
}

int
RS_SceneFrame_PlaceWireX(
    struct RS_SceneFrame const* frame,
    int wire_x)
{
    assert(frame);
    return frame->translate ? RS_SceneFrame_WireToDrawnX(frame, wire_x) : wire_x;
}

int
RS_SceneFrame_PlaceWireZ(
    struct RS_SceneFrame const* frame,
    int wire_z)
{
    assert(frame);
    return frame->translate ? RS_SceneFrame_WireToDrawnZ(frame, wire_z) : wire_z;
}

int
RS_SceneFrame_PlaceWireFineX(
    struct RS_SceneFrame const* frame,
    int wire_fine_x)
{
    assert(frame);
    return frame->translate ? wire_fine_x + RS_SceneFrame_DeltaX(frame) * 128 : wire_fine_x;
}

int
RS_SceneFrame_PlaceWireFineZ(
    struct RS_SceneFrame const* frame,
    int wire_fine_z)
{
    assert(frame);
    return frame->translate ? wire_fine_z + RS_SceneFrame_DeltaZ(frame) * 128 : wire_fine_z;
}

int
RS_SceneFrame_PlacedBaseX(struct RS_SceneFrame const* frame)
{
    assert(frame);
    return frame->translate ? frame->drawn_x : frame->logical_x;
}

int
RS_SceneFrame_PlacedBaseZ(struct RS_SceneFrame const* frame)
{
    assert(frame);
    return frame->translate ? frame->drawn_z : frame->logical_z;
}

int
RS_SceneFrame_PlaceAbsX(
    struct RS_SceneFrame const* frame,
    int abs_x)
{
    return abs_x - RS_SceneFrame_PlacedBaseX(frame);
}

int
RS_SceneFrame_PlaceAbsZ(
    struct RS_SceneFrame const* frame,
    int abs_z)
{
    return abs_z - RS_SceneFrame_PlacedBaseZ(frame);
}

int
RS_SceneFrame_PlacedToAbsX(
    struct RS_SceneFrame const* frame,
    int placed_x)
{
    return placed_x + RS_SceneFrame_PlacedBaseX(frame);
}

int
RS_SceneFrame_PlacedToAbsZ(
    struct RS_SceneFrame const* frame,
    int placed_z)
{
    return placed_z + RS_SceneFrame_PlacedBaseZ(frame);
}
