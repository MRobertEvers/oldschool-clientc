#ifndef SRC_GAME_TASK_EXEC_ENTITY_INFO_H
#define SRC_GAME_TASK_EXEC_ENTITY_INFO_H

/*
 * PLAYER_INFO / NPC_INFO application tasks: decode the command stream (pure
 * CPU), then walk the ops, awaiting cache loads (npc configs, appearance
 * idk/obj configs + models, sequences) before each spawn/appearance apply —
 * the packet's own task context, never a blocking drain. Awaited by
 * Task_GameProtoExec so packet order holds.
 */

#include <stdint.h>

struct App;

/** Origin shared by all root NPC deltas, including when the local player is
 * aboard. The explicit packet origin takes precedence over the player route. */
void RS_EntityInfo_NpcOrigin(struct App* app, int* out_x, int* out_z, int* out_level);
struct ToriRS_Task;

struct ToriRS_Task*
CreateTask_ExecPlayerInfo(
    struct App* app,
    uint8_t const* data,
    int length);

/** `large`: NPC_INFO_LARGE, decoded by the revision's npc_info_read_large. */
struct ToriRS_Task*
CreateTask_ExecNpcInfo(
    struct App* app,
    uint8_t const* data,
    int length,
    int large);

struct RsprotInfoOp;

/** A replay keyframe's players or npcs (replay/replay_world_apply.c): an op
 *  list already decoded, applied through the same op arms a packet's are.
 *  `ops` is borrowed until the task ends; the npc one addresses the root. */
struct ToriRS_Task*
CreateTask_ExecPlayerInfoOps(
    struct App* app,
    struct RsprotInfoOp const* ops,
    int count);

struct ToriRS_Task*
CreateTask_ExecNpcInfoOps(
    struct App* app,
    struct RsprotInfoOp const* ops,
    int count);

/*
 * Places the local player on a tile of the scene just built (wire-local,
 * 0..103) and level, as osrs1's REBUILD_NORMAL does (startRebuild ->
 * localPlayer.teleport(x, z, false)). The tracked-player list is kept as it
 * is: the placement is the local player's alone.
 */
void
RS_EntityInfo_PlaceLocal(
    struct App* app,
    int local_x,
    int local_z,
    int level);

/*
 * Releases the op-array scratch both decoders borrow from App. Call once at
 * teardown; safe on an App that never ran a packet.
 */
void
Task_EntityInfoScratchFree(struct App* app);

#endif
