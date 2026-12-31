#ifndef V4_PLAYERDATA_VARIABLES_H
#define V4_PLAYERDATA_VARIABLES_H

/*
 * The variables: varps, which the server knows, too; varbits, each some bits of a varp; and varcs,
 * which only scripts have.
 *
 * A script writes a varp inside v3's code, and nobody else would hear of it. So every write of a
 * varp, whoever made it, is noted here, and GameCore takes the notes (PlayerData_TakeVarpChange)
 * directly behind whatever may have written one.
 */
#include <stdbool.h>
#include <stdint.h>

struct PlayerData;
struct VarCManager;
struct VarPManager;

enum VarpChangeKind
{
    VARP_HAS_NEW_VALUE,
    VARP_SENT_BY_SERVER /* also with the value that it had: who listens for it runs again */
};
struct VarpChange
{
    enum VarpChangeKind kind;
    int varp; /* -1: every one */
};
/* The oldest that nobody has taken yet. False: there is none. */
bool
PlayerData_TakeVarpChange(
    struct PlayerData* data,
    struct VarpChange* change);
bool
PlayerData_HasVarpChange(struct PlayerData const* data);

/* ---- varps and varbits ---- */

bool
PlayerData_HasVarp(
    struct PlayerData const* data,
    int varp);
/* 0 for one that this revision does not have. */
int
PlayerData_GetVarp(
    struct PlayerData const* data,
    int varp);
int
PlayerData_GetVarbit(
    struct PlayerData const* data,
    int varbit);
/* The varp that it is some bits of. -1: this revision does not have it. */
int
PlayerData_FindVarpOfVarbit(
    struct PlayerData const* data,
    int varbit);
enum
{
    CLIENT_CODE_PLAIN_SPEECH = 6 /* what is said over the heads: no colours, no effects */
};
/* What it means to the client itself, by the cache. 0: nothing. */
int
PlayerData_GetVarpClientCode(
    struct PlayerData const* data,
    int varp);
/* The varp that means this to the client. -1: there is none. It reads the types of all: once, when
 * they are here. */
int
PlayerData_FindVarpByClientCode(
    struct PlayerData const* data,
    int client_code);
/* To read many of them, or for v3's functions that read them. */
struct VarPManager const*
PlayerData_GetVarps(struct PlayerData const* data);

/* The server's value. */
void
PlayerData_SetVarp(
    struct PlayerData* data,
    int varp,
    int value);
void
PlayerData_SetVarpLong(
    struct PlayerData* data,
    int varp,
    int64_t value);
/* The client's own, that the server has not confirmed: PlayerData_SyncVarps takes it back. */
void
PlayerData_SetVarpOptimistic(
    struct PlayerData* data,
    int varp,
    int value);
void
PlayerData_SyncVarps(struct PlayerData* data); /* back to what the server last said */
void
PlayerData_ResetVarps(struct PlayerData* data); /* all to 0 */

/* An npc or a loc of the cache that is one of several, by the value of a varbit or a varp. */
struct VarpTransform
{
    int const* ids;
    int count;
    int varbit; /* -1: `varp` it is */
    int varp;
};
/* Which one it is now. -1: it is not there. */
int
PlayerData_ResolveTransform(
    struct PlayerData const* data,
    struct VarpTransform const* transform);
bool
PlayerData_IsTransformOfVarp(
    struct PlayerData const* data,
    struct VarpTransform const* transform,
    int varp);

/* ---- varcs: numbers, and by numbers of their own texts ---- */

int
PlayerData_GetVarc(
    struct PlayerData const* data,
    int varc);
void
PlayerData_SetVarc(
    struct PlayerData* data,
    int varc,
    int value);
char const*
PlayerData_GetVarcText(
    struct PlayerData const* data,
    int varc);
void
PlayerData_SetVarcText(
    struct PlayerData* data,
    int varc,
    char const* text);
struct VarCManager const*
PlayerData_GetVarcs(struct PlayerData const* data);

#endif
