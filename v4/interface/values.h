#ifndef V4_INTERFACE_VALUES_H
#define V4_INTERFACE_VALUES_H

/*
 * A part of Interface: what a packet or a script puts on a node. Each value has this one home. One
 * that is not for this kind of node, as a model for a text, is left out.
 *
 * What is locked (a sprite, an icon, a font, a model, an animation) is handed over first:
 * interface/interface.h, Interface_TakeSprite and Interface_TakeNamed.
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;

void
Interface_SetText(
    struct Interface* ui,
    int32_t node,
    char const* text);
/* True: it was hidden, and is not any more. */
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

/* `icon` Scene's number; -1: none, for the obj is seen as a model. `obj` -1: nothing is there.
 * `number_mode`: v3's, when its count is written on it. What a plugin had put there is gone. */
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
/* What was written there last. -1: nothing, or it is no component for a model. */
int
Interface_ShownModel(
    struct Interface const* ui,
    int32_t node);
void
Interface_SetPose(
    struct Interface* ui,
    int32_t node,
    struct InterfacePose const* pose);
/* From where it is seen: with roll 0, or with the roll and at the zoom (0: as it is) that it
 * has. */
void
Interface_FaceModel(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw);
void
Interface_TurnModel(
    struct Interface* ui,
    int32_t node,
    int pitch,
    int yaw,
    int zoom);
/* It goes on turning. */
void
Interface_SetTurning(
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
/* This frame of it, which stays until the next call. */
void
Interface_HoldAnimation(
    struct Interface* ui,
    int32_t node,
    int sequence,
    int frame);

/* Components that show the player: the cache marks them (client codes 327 and 328). `at`: 0 before
 * the first. False: there are no more. */
struct InterfaceFigure
{
    int32_t node;
    int group;
    bool is_dressed_anew; /* 328: it is as he is, in each step */
    int model;            /* v3's name; -1: none yet */
    int animation;
};
bool
Interface_NextFigure(
    struct Interface const* ui,
    int* at,
    struct InterfaceFigure* figure);

/* ---- "Please wait..." ----
 * It stands on the component until the server answers, which any open and any close is. -1: on
 * none. */

void
Interface_SetWaiting(
    struct Interface* ui,
    int component);
bool
Interface_IsWaiting(struct Interface const* ui);

#endif
