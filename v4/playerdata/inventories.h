#ifndef V4_PLAYERDATA_INVENTORIES_H
#define V4_PLAYERDATA_INVENTORIES_H

/* The inventories that the server has sent: the backpack, what is worn, the bank, a shop. By the
 * server's number of each, or by the component that shows it. */
#include <stdbool.h>

struct InvManager;
struct PktUpdateInvPartialEntry;
struct PlayerData;

struct InvManager const*
PlayerData_GetInventories(struct PlayerData const* data);
/* 0 for one that the server has not sent. */
int
PlayerData_CountInventorySlots(
    struct PlayerData const* data,
    int inv);
/* `*obj` -1: the slot is empty. False: there is no such slot. */
bool
PlayerData_GetItem(
    struct PlayerData const* data,
    int inv,
    int slot,
    int* obj,
    int* count);

/* All of it: `slots` items, -1 for none. */
void
PlayerData_SetInventory(
    struct PlayerData* data,
    int inv,
    int const* objs,
    int const* counts,
    int slots);
/* Some of its slots. It grows if one is behind its end. */
void
PlayerData_SetInventorySlots(
    struct PlayerData* data,
    int inv,
    struct PktUpdateInvPartialEntry const* slots,
    int count);
void
PlayerData_EmptyInventory(
    struct PlayerData* data,
    int inv);
/* A new session: the server sends them all again. */
void
PlayerData_ForgetInventories(struct PlayerData* data);

/* An item is dragged onto another slot: the two change places, or those between make room. */
void
PlayerData_SwapItems(
    struct PlayerData* data,
    int inv,
    int from,
    int to);
void
PlayerData_InsertItem(
    struct PlayerData* data,
    int inv,
    int from,
    int to);

#endif
