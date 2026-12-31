#ifndef V4_INTERFACE_COMPONENT_VALUES_H
#define V4_INTERFACE_COMPONENT_VALUES_H

/*
 * A part of Interface: what a packet or a script puts on a node. Each value has this one home. One
 * that is not for this kind of node, as a model for a text, is left out.
 *
 * What is locked (a sprite, an icon, a font, a model, an animation) is handed over first:
 * interface/interface.h, Interface_AddSpriteLock and Interface_SetNamedAsset.
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;

void
Interface_SetText(
    struct Interface* ui,
    int32_t node,
    char const* text);
/* "": it has none. It is the tree's, until somebody writes another. */
char const*
Interface_GetText(
    struct Interface const* ui,
    int32_t node);
/* True: it was hidden and is visible now. */
bool
Interface_SetHidden(
    struct Interface* ui,
    int32_t node,
    bool hidden);
void
Interface_SetColour(
    struct Interface* ui,
    int32_t node,
    int rgb);
void
Interface_SetPosition(
    struct Interface* ui,
    int32_t node,
    int x,
    int y);
void
Interface_SetScroll(
    struct Interface* ui,
    int32_t node,
    int x,
    int y);
/* Scene's number; less than 1: none. */
void
Interface_SetSprite(
    struct Interface* ui,
    int32_t node,
    int sprite);
/* v3's name for it. */
void
Interface_SetFont(
    struct Interface* ui,
    int32_t node,
    int font);

/* ---- an item ---- */

/* `icon`: Scene's number, -1 if the obj is shown as a model. `obj` -1: none. `number_mode`:
 * v3's, how the count is written. Removes a plugin's item from it. */
void
Interface_SetItem(
    struct Interface* ui,
    int32_t node,
    int obj,
    int count,
    int icon,
    int number_mode);
/* Nor in anything that lies in it. */
void
Interface_ClearItems(
    struct Interface* ui,
    int32_t node);

/* ---- a model ---- */

/* v3's name for it; -1: none. */
void
Interface_SetModel(
    struct Interface* ui,
    int32_t node,
    int model);
struct InterfacePose
{
    int x; /* moved by so much */
    int y;
    int pitch; /* 2048 is a turn */
    int yaw;
    int roll;
    int zoom; /* 0: as it is */
};
/* The model that the component was given last. -1: none, or it shows no models. */
int
Interface_GetModel(
    struct Interface const* ui,
    int32_t node);
void
Interface_SetPose(
    struct Interface* ui,
    int32_t node,
    struct InterfacePose const* pose);
/* The model's rotation, with roll 0; the position stays. */
void
Interface_SetModelAngle(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw);

/* Rotation and zoom as a packet gives them; the roll stays. */
void
Interface_SetModelAngleAndZoom(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw,
    int zoom);
/* The model keeps rotating at this speed. */
void
Interface_SetModelRotateSpeed(
    struct Interface* ui,
    int32_t node,
    int pitch_speed,
    int yaw_speed);
/* From its beginning, if it is another one. */
void
Interface_SetAnimation(
    struct Interface* ui,
    int32_t node,
    int sequence);
/* Shows this frame of the animation until the next call. */
void
Interface_SetAnimationFrame(
    struct Interface* ui,
    int32_t node,
    int sequence,
    int frame);

/* Components that show the player: the cache marks them (client codes 327 and 328). `at`: 0 before
 * the first. False: there are no more. */
struct InterfacePlayerModel
{
    int32_t node;
    int group;
    bool follows_player; /* 328: it is as he is, in each step */
    int model;           /* v3's name; -1: none yet */
    int animation;
};

/* Goes over the components that show the player (client codes 327 and 328). `at`: 0 before the
 * first. False: no more. */
bool
Interface_NextPlayerModel(
    struct Interface const* ui,
    int* at,
    struct InterfacePlayerModel* figure);

/* ---- "Please wait..." ----
 * It stands on the component until the server answers, which any open and any close is. -1: on
 * none. */

/* "Please wait..." is shown on this component until the server answers. */
void
Interface_SetPausePending(
    struct Interface* ui,
    int component);
bool
Interface_IsPausePending(struct Interface const* ui);

#endif
