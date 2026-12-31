#ifndef INV_MANAGER_H
#define INV_MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** OSRS inventory container ids. */
#define INV_MANAGER_CONTAINER_NONE (-1)
#define INV_MANAGER_CONTAINER_BACKPACK 93
#define INV_MANAGER_CONTAINER_WORN 94
#define INV_MANAGER_CONTAINER_BANK 95
#define INV_MANAGER_CONTAINER_TRADE_SELF 149
#define INV_MANAGER_CONTAINER_TRADE_OTHER 150
#define INV_MANAGER_CONTAINER_SHOP 516
#define INV_MANAGER_CONTAINER_COLLECTION 620

#define INV_MANAGER_DEFAULT_BACKPACK_SLOTS 28
#define INV_MANAGER_DEFAULT_WORN_SLOTS 14

/** Ceiling on a container widened by the wire. The osrs230 parser already
 *  refuses an UPDATE_INV_FULL capacity above this; a partial's slot index is a
 *  gSmart and is not otherwise bounded, so growth stops here rather than
 *  letting one bad index size the allocation. The largest real container is the
 *  bank at 1410 slots. */
#define INV_MANAGER_MAX_SLOTS 4096

#define INV_MANAGER_SOURCE_INVALID (-1)
/** Named sources: what a RevConfig or a caller binds by name. An inventory the
 *  server transmits takes none (InvManager_ServerContainer). The cap stays below
 *  93, the first server container id, so a source index never reads as one
 *  (inv_resolve_container_id). */
#define INV_MANAGER_SOURCE_MAX 64
#define INV_MANAGER_SOURCE_NAME_MAX 64

#define INV_MANAGER_SOURCE_NAME_BACKPACK "inventory"
#define INV_MANAGER_SOURCE_NAME_WORN "worn"

/** An empty slot. -1, never 0: obj id 0 is a real item (Dwarf remains,
 *  `0=mcannonremains`), and every wire parser stores the slot as `wire - 1`
 *  (osrs239_parse.c UPDATE_INV_FULL/PARTIAL), so -1 is what the server sent
 *  for "nothing here". An occupied slot is `obj_id > INV_MANAGER_EMPTY_OBJ_ID`,
 *  i.e. `obj_id >= 0`. */
#define INV_MANAGER_EMPTY_OBJ_ID (-1)
#define INV_MANAGER_NO_SCENE_ID (-1)
#define INV_MANAGER_NO_SELECTION (-1)

struct InvSlot
{
    int obj_id;
    int obj_count;
    int scene_id;
    int atlas_index;
};

struct InvContainer
{
    int inv_id;
    int slot_count;
    struct InvSlot* slots;
};

struct InvSource
{
    char name[INV_MANAGER_SOURCE_NAME_MAX];
    int container_id;
    int slot_count;
    bool used;
};

struct InvSelection
{
    int source_id;
    int slot;
};

/** Callback when a container changes (for onInvTransmit). */
typedef void (*InvManager_ChangeFn)(
    void* userdata,
    int container_id);

struct InvManager
{
    /** Every inventory the session was told about, kept for the session as the
     *  client keeps them (deob: a hash table of containers, unbounded). Grown as
     *  needed: a pointer into it lasts until the next new container. It held 96,
     *  and a wire inventory took one of 64 sources too, so the 63rd shop a
     *  session opened was empty. */
    struct InvContainer* containers;
    int container_count;
    int container_capacity;

    struct InvSource sources[INV_MANAGER_SOURCE_MAX];
    int source_count;

    struct InvSelection selection;

    InvManager_ChangeFn change_fn;
    void* change_userdata;
};

/**
 * Does this slot hold an item whose icon has not been baked yet?
 *
 * `obj_id >= 0` with `scene_id == INV_MANAGER_NO_SCENE_ID` is an item the
 * container knows about and the scene cannot draw. The client asks this of
 * the slots of a container that changed (the change callback), and bakes an
 * icon for each slot that answers yes; an empty slot never wants one.
 */
bool
InvManager_SlotWantsIcon(struct InvSlot const* slot);

void
InvManager_Init(struct InvManager* mgr);

void
InvManager_Free(struct InvManager* mgr);

void
InvManager_SetChangeCallback(
    struct InvManager* mgr,
    InvManager_ChangeFn fn,
    void* userdata);

/** Resolve or register a named inventory source. Returns source id or INVALID. */
int
InvManager_ResolveSource(
    struct InvManager* mgr,
    char const* name);

/** The container of an inventory the server names, made when new and widened to
 *  `slot_count` (0: as it is). It takes no source. */
struct InvContainer*
InvManager_ServerContainer(
    struct InvManager* mgr,
    int container_id,
    int slot_count);

/** Register a container by numeric id. Returns source id or INVALID. */
int
InvManager_EnsureContainer(
    struct InvManager* mgr,
    int container_id,
    int slot_count,
    char const* display_name);

int
InvManager_ContainerForSource(
    struct InvManager const* mgr,
    int source_id);

struct InvContainer*
InvManager_GetContainer(
    struct InvManager* mgr,
    int container_id);

struct InvContainer const*
InvManager_FindContainer(
    struct InvManager const* mgr,
    int container_id);

bool
InvManager_GetSlot(
    struct InvManager const* mgr,
    int source_id,
    int slot,
    struct InvSlot* out);

bool
InvManager_SetSlot(
    struct InvManager* mgr,
    int source_id,
    int slot,
    struct InvSlot const* data);

bool
InvManager_ClearSlot(
    struct InvManager* mgr,
    int source_id,
    int slot);

/** Replace all slots (empty beyond count cleared). scene_id left as NO_SCENE. */
bool
InvManager_ApplyFull(
    struct InvManager* mgr,
    int container_id,
    int const* obj_ids,
    int const* obj_counts,
    int count);

/** Update individual slots without clearing others. */
bool
InvManager_ApplyPartial(
    struct InvManager* mgr,
    int container_id,
    int const* slots,
    int const* obj_ids,
    int const* obj_counts,
    int count);

/** CS2-style: item id at slot, or EMPTY if miss. */
int
InvManager_GetObj(
    struct InvManager const* mgr,
    int container_id,
    int slot);

/** CS2-style: stack size at slot. */
int
InvManager_GetNum(
    struct InvManager const* mgr,
    int container_id,
    int slot);

/** CS2-style: total quantity of obj_id across slots. */
int
InvManager_Total(
    struct InvManager const* mgr,
    int container_id,
    int obj_id);

/** CS2-style: slot capacity, or 0 if unknown. */
int
InvManager_Size(
    struct InvManager const* mgr,
    int container_id);

bool
InvManager_SwapSlots(
    struct InvManager* mgr,
    int source_id,
    int slot_a,
    int slot_b);

void
InvManager_SelectionReset(struct InvManager* mgr);

void
InvManager_SelectionSet(
    struct InvManager* mgr,
    int source_id,
    int slot);

void
InvManager_SelectionClear(struct InvManager* mgr);

bool
InvManager_SelectionIsSet(struct InvManager const* mgr);

bool
InvManager_SelectionMatches(
    struct InvManager const* mgr,
    int source_id,
    int slot);
/* --- session checkpoint (replay/replay_checkpoint.h) ---------------------
 * A private copy of every container, the named sources and the selection.
 * Restore replaces them whole and fires no change callback. */
struct InvManager*
InvManager_CheckpointTake(struct InvManager const* mgr);

void
InvManager_CheckpointRestore(
    struct InvManager* mgr,
    struct InvManager const* cp);

/** Accepts NULL. */
void
InvManager_CheckpointFree(struct InvManager* cp);

size_t
InvManager_CheckpointBytes(struct InvManager const* cp);

/** 1 when equal; else 0 and the first difference in `why`. */
int
InvManager_CheckpointEqual(
    struct InvManager const* a,
    struct InvManager const* b,
    char* why,
    int why_cap);

#endif /* INV_MANAGER_H */
