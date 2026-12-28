#ifndef WORLD_ENTITY_PROJECTILE_H
#define WORLD_ENTITY_PROJECTILE_H

#include "entity_facets.h"

#include <stdbool.h>
#include <stdint.h>

/** No target entity — the projectile flies to its fixed destination tile
 * (reference ClientProj.target == 0). */
#define WORLD_PROJECTILE_TARGET_NONE 0

/*
 * An end that stands on a boat's deck, named by its absolute tile in the deck's
 * staging square (deob Statics.method8271: `views.method1423(x, z)`). Every
 * projectile flies in the root world, and a deck moves and turns in it, so the
 * tile is looked up again whenever the end is read.
 */
struct WorldEntity_ProjectileDeckTile
{
    bool aboard;
    int tile_x;
    int tile_z;
};

struct WorldEntity_Projectile
{
    /** The scene element it is drawn with, -1 until its body has landed: the
     *  projectile exists, flies and is found by a later packet from its
     *  packet on, and draws once its model is here (app/app_tasks_effects.c). */
    int element_id;
    /** Its spawn serial (World.effect_serial at spawn, never 0): with the pool
     *  index, the key a pending body names it by, so a body for a projectile
     *  whose slot was reused finds a different serial and lands nowhere. */
    uint32_t serial;
    /** The source's plane: the one the projectile is painted on (rev-239
     *  method4319 adds it on field374, the source level). */
    int level;
    /** The destination's plane: the one the landing height is sampled on
     *  (rev-239 method8271 called with field357). */
    int dst_level;

    /* Launch params (world units / ticks). src_x/src_z/h1 are fixed at spawn
     * unless `source` names an actor, in which case the first launched cycle
     * re-reads them from that actor. */
    int src_x;
    int src_z;
    int h1;
    /** Height above the source ground the arc starts at (the wire start
     *  height, already x4). Kept so a source actor's ground can be re-read. */
    int start_height;
    int end_height;
    int t1;
    int t2;
    int angle;
    int startpos;

    /** Wire target-entity id (reference MAP_PROJANIM targetEntity, `g2b`):
     * `slot + 1` for an NPC, `-(slot) - 1` for a player (the local player
     * included, via its server pid), WORLD_PROJECTILE_TARGET_NONE for none.
     * Kept in the wire encoding rather than split into kind+slot so the
     * despawn/re-sync id space stays the server's. */
    int target;
    /** Wire source-actor id, same encoding as `target` (rev-239 MapProjAnimV2
     *  `source_index`, Statics.method8271's first argument);
     *  WORLD_PROJECTILE_TARGET_NONE when the packet names none. */
    int source;
    /** The destination as the packet stated it. rev-239 aims back here every
     *  cycle the target actor cannot be found. */
    int wire_dst_x;
    int wire_dst_z;
    /** The ends the packet named on a deck (World_ProjectileSourceAboard,
     *  World_ProjectileTargetAboard). A deck that has left keeps the end where
     *  it last was. */
    struct WorldEntity_ProjectileDeckTile src_deck;
    struct WorldEntity_ProjectileDeckTile dst_deck;

    /** The spotanimtype this projectile draws (MAP_PROJANIM's id), -1 for a
     *  model-only one (the debug hotkey). World never reads it; the quest
     *  driver does (DriveUi_Projectiles). Set by the spawner after
     *  World_ProjectileSpawn. */
    int spotanim_id;
    /** The spotanimtype's seq, still to be bound to the element; -1 once
     *  bound or for none. rev-239 class50.method940 steps a projectile's
     *  animation only on cycles >= t1, so frame 0 is the launch, not the
     *  packet: the app binds it on the first launched frame. World never
     *  reads it. */
    int unbound_seq;

    /* Dynamic state. dst_x/dst_z are re-aimed every cycle at the target
     * entity's live draw position while it stays synced (reference
     * addProjectiles); with no target they hold the spawn destination. */
    int dst_x;
    int dst_z;
    /** The target is aboard: its height is measured from the root ground under
     *  the hull, this point and plane of it, not under dst_x/dst_z. */
    bool dst_over_hull;
    int dst_hull_x;
    int dst_hull_z;
    int dst_hull_level;
    int cycle;
    bool launched;
    double x;
    double y;
    double z;
    double vx;
    double vy;
    double vz;
    double velocity;
    double ay;
    struct WorldEntityFacet_OrientationPYR orientation;

    /*
     * A rev-241 scripted projectile (SCRIPTEDPROJ_ADD, deob class56): no arc,
     * no velocity. Every cycle from t1 the position is the ORIGIN plus the
     * three curve clientscripts' answers on the progress, along the axes of
     * origin -> target (class56.method1439). The fields above that it shares
     * are the ends (src/dst, levels, heights, source/target ids), the times and
     * x/y/z/orientation; vx..ay go unused.
     */
    bool scripted;
    /** H (sideways), A (up) and T (along) curve clientscript ids. */
    int curve[3];
    /** The curves' answers for the coming step, and the progress they were
     *  asked at (World_ProjectileCurvesNext); -1: none. It flies them from the
     *  step it has a body on -- the body lands once its curve scripts and every
     *  script they call are resident. Until then its clock runs, its start is
     *  read and it stays there, drawing nothing. */
    int curve_progress;
    int curve_value[3];
    /** Fine offsets added to each end after its actor or tile is found. */
    int src_offset_x;
    int src_offset_z;
    int dst_offset_x;
    int dst_offset_z;
    /** The fixed start, read once at the first launched cycle (the deob's
     *  field508/field517/field510). */
    float origin_x;
    float origin_y;
    float origin_z;
    /** The server's id for it (deob field1698's key). */
    int scripted_slot;
    /** SCRIPTEDPROJ_CHANGE's new target (deob field507), taken at the end of
     *  the next step; world units, as dst_x/dst_z. */
    bool retarget_pending;
    int retarget_dst_x;
    int retarget_dst_z;
    int retarget_dst_level;
    int retarget_offset_x;
    int retarget_offset_z;
    int retarget_height;
    int retarget_target;
    struct WorldEntity_ProjectileDeckTile retarget_deck;
    /** Once retargeted the curves restart from where it was: progress runs
     *  0..1 over what was left (deob field521/field520). */
    bool rebased;
    float rebase_progress;
    /** The p->cycle the freeze ends on, -1 when none (deob field511). */
    int freeze_until;
    /** The projectile ends when the freeze does (deob field512). */
    bool delete_on_freeze_end;
};

/* A rev-241 SCRIPTEDPROJ_ADD, in absolute tiles. Heights are raw (no x4); the
 * offsets fine units; `source`/`target` MAP_PROJANIM's actor encoding (0 =
 * none); `curve` the H, A and T clientscripts. */
struct WorldEntity_ScriptedProjSpec
{
    int src_x;
    int src_z;
    int src_level;
    int src_offset_x;
    int src_offset_z;
    int src_height;
    int source;
    int dst_x;
    int dst_z;
    int dst_level;
    int dst_offset_x;
    int dst_offset_z;
    int dst_height;
    int target;
    int spotanim_id;
    int start_delay;
    int end_delay;
    int curve[3];
    int slot;
};

#endif
