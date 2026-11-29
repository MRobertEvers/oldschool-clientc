#ifndef WORLD_ENTITY_PLAYER_H
#define WORLD_ENTITY_PLAYER_H

#include "entity_facets.h"
#include "entity_tint.h"
#include "entity_freeze.h"
#include "entity_transparency.h"

/* WorldEntity_Player.body.npc_id when the mounted model is not an npc's: built
 * from the appearance slots, or an empty model because the transmog's multinpc
 * selected nothing. Every other value is the npc type the body was built from. */
#define WORLD_PLAYER_BODY_FROM_SLOTS (-1)
#define WORLD_PLAYER_BODY_HIDDEN (-2)

/* Attached-graphic slots: the rev-239 player wears one graphic per numbered
 * slot, as an npc does, and a SPOTANIM entry replaces only its own. The ToA
 * Kephri dung marker (slot 0) stays up under a ranged launch (slot 1). Every
 * slot byte is its own (WorldEntityFacet_EntitySpotanims). */

struct WorldEntity_Player
{
    int element_id;
    /** The map editor's spawn preview of the play account, not a player of
     *  any game: the menu offers "Select player" and no ops. */
    bool editor_preview;
    struct WorldEntityFacet_GridPosition grid_position;
    struct WorldEntityFacet_DrawPosition draw_position;
    struct WorldEntityFacet_ViewPlacement view_placement;
    struct WorldEntityFacet_Orientation orientation;
    struct WorldEntityFacet_Pathing pathing;
    struct WorldEntityFacet_IdleAnimations idle_animations;
    struct WorldEntityFacet_Animation animation;
    struct WorldEntityFacet_Facing facing;
    struct WorldEntityFacet_Combat combat;
    struct WorldEntityFacet_Chat chat;
    struct WorldEntityFacet_Appearance appearance;
    struct WorldEntityFacet_ExactMove exact_move;
    struct WorldEntityFacet_EntitySpotanims spotanims;
    char name[32];
    /** The name decorations (NAME_EXTRAS, rev-239 0x2000: deob Statics
     *  .method3160 into class60.field553): printed before the name, after it,
     *  and after the combat level wherever the name is (the minimenu row,
     *  Statics ~29047). Empty until sent; a RESET block empties them. */
    char name_extras[3][64];
    int combat_level;
    int gender;
    int headicon;
    /** The appearance block's "hidden" byte, 1 as sent (rev-239 class60
     *  .field551, staff only): as the server said it, whoever looks. What a
     *  client hides for it is the client's rule (the public-chat answer,
     *  RS_ServerState_PublicChatShown). 0 until an appearance says so. */
    int hidden;
    /** The World's scene_cycle of the last dynamics pass that put this player
     *  in the scene (deob Actor.field1463, set by Statics.method10053 after
     *  its tile claim), -1 before any. A player stacked on a tile another
     *  claimed this pass, out of the scene or hidden is not stamped: the
     *  reference draws a name only over a player whose stamp is the current
     *  cycle (app_overlay_player_drawn). */
    int drawn_scene_cycle;
    /** The PK skull (rev-239 appearance's skull byte, deob class60.field530:
     *  a frame of `headicons_pk`), -1 for none; drawn below the prayer icon
     *  (app_overlay_build_player_headicons). A classic lane's skull rides in
     *  `headicon`'s mask instead. */
    int skull_icon;
    /** Team-cape id folded out of the worn equipment when the appearance was
     *  applied (reference ClientPlayer.team, ObjType.team opcode 115). 0 = no
     *  team. Read only by the "Attack" minimenu row. */
    int team;
    /** Server player slot (pid) this entity mirrors; -1 = local/unsynced. */
    int server_pid;
    /** Unique for the World's life (World.entity_spawn_serial): with
     *  server_pid it names this player, never a later one in the same slot. */
    uint32_t spawn_serial;
    /** The npc type the appearance says this player is drawn as (the 239
     *  block's 0xffff first equipment entry, p_transmogrify); -1 = the
     *  player's own body. Reference ClientPlayer.transmog (LostCity
     *  ClientPlayer.ts setAppearance) / PlayerAppearance.npcTransformId. */
    int transmog_npc_id;
    /** The footprint a placement centres the player on: the transmog npc
     *  type's own `size` while transmogged and its config is resident, else 1.
     *  Reference Player.transformedSize() (deob Player.java), read only by
     *  Player.resetPath -- a teleport/placement puts the model at
     *  tile*128 + size*64; walking steps keep the 1-tile centre, since a
     *  player's Actor.size is never set. Kept by app_world_reconcile_player_body. */
    int transmog_size;
    /** What the scene element's model was built from: the appearance
     *  slots with any held-item override of the playing seq folded in
     *  (reference ClientPlayer.getSequencedModel: replaceheldleft/right swap
     *  slot 5 / slot 3), the colours and the gender. The body is DERIVED --
     *  the per-frame pass rebuilds it whenever the wanted key differs from
     *  this one and every part of the wanted body is resident, and until
     *  then the element keeps the last whole body. Content, not a counter:
     *  whatever changed the wanted body, the comparison sees it. */
    struct
    {
        int slots[12];
        int colors[5];
        int gender;
        /** The npc type the mounted model was built from when the body is a
         *  transmog (multinpc already resolved); -1 = built from the slots. */
        int npc_id;
    } body;
    /** The last wanted body app_world_reconcile_player_body could not build
     *  and so asked to be fetched: its slots, the appearance under them, the
     *  gender, and the provider's drop revision then. Asked again only when
     *  one of them moves -- a part evicted after the fetch landed moves the
     *  revision -- so a part the cache does not hold is not asked for every
     *  frame. `asked` 0: nothing asked yet. */
    struct
    {
        int asked;
        int slots[12];
        int appearance[12];
        int gender;
        uint64_t drop_revision;
    } body_ask;

    /** P_LOCMERGE / LOC_MERGE (ClientPlayer.locStartCycle/locStopCycle): while
     *  world->cycle is in [loc_start_cycle, loc_stop_cycle) the loc's model is
     *  meant to ride with this player. loc_merge_id is the base loc type; -1 =
     *  inactive. */
    /** Rev-239 PLAYER_INFO tinting (`p_tint`): the body drawn recoloured
     *  while world->cycle is in its window. Zeroed (weight 0) = none. Applied
     *  per frame by app_world_sync_player_tints. */
    struct WorldEntityTint tint;
    /** Rev-241 PLAYER_INFO transparency (`p_transparency`, flag 0x10000): the
     *  same state an npc's fade lives in (deob class83.field844, class17).
     *  Applied per frame by app_world_sync_player_transparency. */
    struct WorldEntityTransparency transparency;
    /** FREEZE windows and the frozen drawing (entity_freeze.h). */
    struct WorldEntityFreeze freeze;

    int loc_start_cycle;
    int loc_stop_cycle;
    int loc_merge_id;
    int loc_merge_shape;
    int loc_merge_angle;

    /**
     * The newest SEQUENCE op the server sent this player, a stop (-1)
     * included, the world cycle it was applied on, and how many starts (a
     * seq >= 0) have been applied: what both lanes' drive rows read
     * (`anim` = this seq until its length runs out; the local player's
     * `seq_starts`). The drawn track (animation.primary) is parked while its
     * frames load and never ends while they are missing (live lane audit,
     * 2026-10-10); scriptrun never steps it at all.
     */
    int seq_sent_id;
    int seq_sent_cycle;
    int seq_sent_count;
};

#endif
