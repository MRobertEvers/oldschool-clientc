#include "playerdata/variables.h"

#include "mem/torirs_mem.h"
#include "playerdata/player_data_internal.h"

#include <assert.h>

#define FIRST_CAPACITY 32

/* ---- the notes ---- */

static void
note_varp_change(
    struct VarpChanges* changes,
    enum VarpChangeKind kind,
    int varp)
{
    if( changes->count == changes->capacity )
    {
        changes->capacity = changes->capacity ? changes->capacity * 2 : FIRST_CAPACITY;
        changes->list = ToriMem_Realloc(
            ToriMem_Session(), changes->list, (size_t)changes->capacity * sizeof(changes->list[0]));
        assert(changes->list);
    }
    changes->list[changes->count++] = (struct VarpChange){ .kind = kind, .varp = varp };
}

/* v3 calls these two, in the middle of a write. */
static void
note_new_value(
    void* data,
    int varp)
{
    note_varp_change(&((struct PlayerData*)data)->varp_changes, VARP_HAS_NEW_VALUE, varp);
}

static void
note_sent_by_server(
    void* data,
    int varp)
{
    note_varp_change(&((struct PlayerData*)data)->varp_changes, VARP_SENT_BY_SERVER, varp);
}

bool
PlayerData_TakeVarpChange(
    struct PlayerData* data,
    struct VarpChange* change)
{
    struct VarpChanges* changes;

    assert(data);
    assert(change);
    changes = &data->varp_changes;
    if( changes->taken == changes->count )
        return false;
    *change = changes->list[changes->taken++];
    if( changes->taken == changes->count )
        changes->taken = changes->count = 0;
    return true;
}

bool
PlayerData_HasVarpChange(struct PlayerData const* data)
{
    assert(data);
    return data->varp_changes.taken < data->varp_changes.count;
}

void
PlayerData_InitVariables(struct PlayerData* data)
{
    VarPManager_Init(&data->varps);
    VarPManager_SetChangeCallback(&data->varps, note_new_value, data);
    VarPManager_SetServerUpdateCallback(&data->varps, note_sent_by_server, data);
    VarCManager_Init(&data->varcs);
}

void
PlayerData_FreeVariables(struct PlayerData* data)
{
    VarPManager_Free(&data->varps);
    VarCManager_Free(&data->varcs);
    ToriMem_Free(ToriMem_Session(), data->varp_changes.list);
}

/* ---- varps and varbits ---- */

bool
PlayerData_HasVarp(
    struct PlayerData const* data,
    int varp)
{
    assert(data);
    return VarPManager_Slot(&data->varps, varp) >= 0;
}

int
PlayerData_GetVarp(
    struct PlayerData const* data,
    int varp)
{
    assert(data);
    return VarPManager_GetVarp(&data->varps, varp);
}

int
PlayerData_GetVarbit(
    struct PlayerData const* data,
    int varbit)
{
    assert(data);
    return VarPManager_GetVarbit(&data->varps, varbit);
}

int
PlayerData_FindVarpOfVarbit(
    struct PlayerData const* data,
    int varbit)
{
    assert(data);
    return VarPManager_VarbitBaseVar(&data->varps, varbit);
}

int
PlayerData_GetVarpClientCode(
    struct PlayerData const* data,
    int varp)
{
    assert(data);
    return VarPManager_GetClientcode(&data->varps, varp);
}

int
PlayerData_FindVarpByClientCode(
    struct PlayerData const* data,
    int client_code)
{
    assert(data);
    return VarPManager_FindClientcode(&data->varps, client_code);
}

struct VarPManager const*
PlayerData_GetVarps(struct PlayerData const* data)
{
    assert(data);
    return &data->varps;
}

void
PlayerData_SetVarp(
    struct PlayerData* data,
    int varp,
    int value)
{
    assert(data);
    (void)VarPManager_ApplyLarge(&data->varps, varp, value);
}

void
PlayerData_SetVarpLong(
    struct PlayerData* data,
    int varp,
    int64_t value)
{
    assert(data);
    (void)VarPManager_ApplyLong(&data->varps, varp, value);
}

void
PlayerData_SetVarpOptimistic(
    struct PlayerData* data,
    int varp,
    int value)
{
    assert(data);
    VarPManager_SetVarpOptimistic(&data->varps, varp, value);
}

void
PlayerData_SyncVarps(struct PlayerData* data)
{
    assert(data);
    VarPManager_ApplySync(&data->varps);
}

void
PlayerData_ResetVarps(struct PlayerData* data)
{
    assert(data);
    VarPManager_ResetAll(&data->varps);
}

int
PlayerData_ResolveTransform(
    struct PlayerData const* data,
    struct VarpTransform const* transform)
{
    assert(data);
    assert(transform);
    return VarPManager_ResolveTransform(
        &data->varps, transform->ids, transform->count, transform->varbit, transform->varp);
}

bool
PlayerData_IsTransformOfVarp(
    struct PlayerData const* data,
    struct VarpTransform const* transform,
    int varp)
{
    assert(data);
    assert(transform);
    return VarPManager_TransformDependsOnVarp(
        &data->varps, transform->ids, transform->count, transform->varbit, transform->varp, varp);
}

/* ---- varcs ---- */

int
PlayerData_GetVarc(
    struct PlayerData const* data,
    int varc)
{
    assert(data);
    return VarCManager_GetInt(&data->varcs, varc);
}

void
PlayerData_SetVarc(
    struct PlayerData* data,
    int varc,
    int value)
{
    assert(data);
    VarCManager_SetInt(&data->varcs, varc, value);
}

char const*
PlayerData_GetVarcText(
    struct PlayerData const* data,
    int varc)
{
    assert(data);
    return VarCManager_GetString(&data->varcs, varc);
}

void
PlayerData_SetVarcText(
    struct PlayerData* data,
    int varc,
    char const* text)
{
    assert(data);
    VarCManager_SetString(&data->varcs, varc, text);
}

struct VarCManager const*
PlayerData_GetVarcs(struct PlayerData const* data)
{
    assert(data);
    return &data->varcs;
}
