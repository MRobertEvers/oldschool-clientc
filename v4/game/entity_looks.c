#include "game/entity_looks.h"

#include "configs/configs.h"
#include "engine/player_appearance.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint_part.h"
#include "game/recipes.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "streams/rsprot_info.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

static void
want(
    struct GameCore* core,
    int entity,
    struct SceneRecipe const* recipe)
{
    GameCore_SetLook(core, entity, Scene_LockBody(core->scene, recipe));
}

/* ---- players ---- */

/* Every kit and obj that a recipe names has been asked of Configs then. */
static void
know_worn(
    struct GameCore* core,
    int const slots[12])
{
    for( int i = 0; i < 12; i++ )
        if( Appearance_SlotKind(slots[i]) == APPEARANCE_SLOT_KIT )
            (void)Configs_Idk(core->configs, Appearance_SlotKit(slots[i]));
        else if( Appearance_SlotKind(slots[i]) == APPEARANCE_SLOT_OBJ )
            (void)Configs_Obj(core->configs, Appearance_SlotObj(slots[i]));
}

/* An action that plays now may put something in his hands, over what he wears there. */
static bool
acts(struct WorldEntityFacet_Animation const* anim)
{
    return anim->primary.anim_id > 0 && anim->primary.delay == 0;
}

static void
fill_hands(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    int slots[12])
{
    struct ConfigsSeq const* sequence;

    if( !acts(&player->animation) )
        return;
    sequence = Configs_Seq(core->configs, player->animation.primary.anim_id);
    if( sequence->held_right >= 0 )
        slots[3] = Appearance_FromCacheValue(sequence->held_right);
    if( sequence->held_left >= 0 )
        slots[5] = Appearance_FromCacheValue(sequence->held_left);
}

static void
dressed(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct SceneRecipe* recipe)
{
    int slots[12];

    memcpy(slots, player->appearance.slots, sizeof(slots));
    fill_hands(core, player, slots);
    know_worn(core, slots);
    Recipe_Player(recipe, slots, player->appearance.colors, player->gender);
}

/* Npcs that the server made mirrors of the player. */
static void
look_mirrors(struct GameCore* core)
{
    struct World_EntityPool const* const npcs = &core->world->root->entities.npc;

    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC const* const npc = World_EntityPoolGet(npcs, i);

        if( World_NpcBodyCustom(core->world->root, npc)->mirror )
            GameCore_UpdateNpcModel(core, npc);
    }
}

void
GameCore_UpdatePlayerModel(
    struct GameCore* core,
    struct WorldEntity_Player* player,
    int npc)
{
    struct SceneRecipe recipe = { .count = 0 };

    assert(player);
    /* The tiles that he stands on from his next step on. */
    player->transmog_size = 1;
    if( player->transmog_npc_id >= 0 &&
        Configs_Npc(core->configs, player->transmog_npc_id)->size > 1 )
        player->transmog_size = (uint8_t)Configs_Npc(core->configs, player->transmog_npc_id)->size;
    if( player->transmog_npc_id < 0 )
        dressed(core, player, &recipe);
    else if( npc >= 0 )
        Recipe_Npc(&recipe, Configs_Npc(core->configs, npc), NULL, &core->revision->features, true);
    want(core, player->element_id, &recipe);
    if( player == GameWorld_LocalPlayer(core->world) )
        look_mirrors(core);
}

/* ---- hands ---- */

struct FilledHands
{
    int pid;
    int sequence;
    bool filled;
};

void
GameCore_SetHeldItemsOfSequence(
    struct GameCore* core,
    int pid,
    int sequence)
{
    struct ConfigsSeq const* const type =
        sequence > 0 ? Configs_Seq(core->configs, sequence) : NULL;

    if( !type || (type->held_right < 0 && type->held_left < 0) )
        return;
    if( core->hands_count == core->hands_cap )
    {
        core->hands_cap = core->hands_cap ? core->hands_cap * 2 : 8;
        core->hands = ToriMem_Realloc(
            ToriMem_Session(), core->hands, (size_t)core->hands_cap * sizeof(*core->hands));
        assert(core->hands);
    }
    core->hands[core->hands_count++] = (struct FilledHands){ .pid = pid, .sequence = sequence };
}

/* World begins an action after its delay, and ends it, and says neither. */
void
GameCore_StepHeldItems(struct GameCore* core)
{
    for( int i = core->hands_count - 1; i >= 0; i-- )
    {
        struct FilledHands* const h = &core->hands[i];
        struct WorldEntity_Player* player = NULL;
        struct WorldEntityFacet_Animation const* anim;
        int index;
        bool given;

        if( RS_EntitySync_FindPlayer(&core->world->sync, h->pid, &index, NULL) )
            player = World_EntityPoolGet(&core->world->root->entities.player, index);
        anim = player ? &player->animation : NULL;
        given = anim && anim->primary.anim_id == h->sequence;
        if( player && h->filled != (given && acts(anim)) )
        {
            h->filled = !h->filled;
            if( player->transmog_npc_id < 0 )
                GameCore_UpdatePlayerModel(core, player, -1);
        }
        if( !given && !(anim && anim->pending_set && anim->pending_anim_id == h->sequence) )
            core->hands[i] = core->hands[--core->hands_count];
    }
}

/* ---- npcs ---- */

/* What a body of this type wears when nothing is said: of each part the first kit that may be
 * chosen. */
static void
first_kits(
    struct GameCore* core,
    int body_type,
    int kits[PLAYER_APPEARANCE_PARTS])
{
    int const band = body_type == 1 ? PLAYER_APPEARANCE_PARTS : 0;

    for( int part = 0; part < PLAYER_APPEARANCE_PARTS; part++ )
        kits[part] = -1;
    for( int id = PLAYER_IDK_SCAN_MAX - 1; id >= 0; id-- )
    {
        struct ToriRS_Idk const* const kit = Configs_Idk(core->configs, id);
        int const part = kit->body_part_id - band;

        if( kit->model_ids_count > 0 && !kit->not_selectable && part >= 0 &&
            part < PLAYER_APPEARANCE_PARTS )
            kits[part] = id;
    }
}

static void
npc_as_player(
    struct GameCore* core,
    struct WorldNpcOverride const* custom,
    struct SceneRecipe* recipe)
{
    int kits[PLAYER_APPEARANCE_PARTS];
    int slots[12];
    int colours[5];

    first_kits(core, custom->body_type, kits);
    Recipe_NpcLook(custom, kits, slots, colours);
    know_worn(core, slots);
    Recipe_Player(recipe, slots, colours, custom->body_type);
}

void
GameCore_UpdateNpcModel(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct WorldNpcOverride const* const custom = World_NpcBodyCustom(core->world->root, npc);
    struct SceneRecipe recipe = { .count = 0 };

    if( custom->active && custom->mirror )
    {
        struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

        if( player )
            dressed(core, player, &recipe);
    }
    else if( custom->active && custom->player )
        npc_as_player(core, custom, &recipe);
    else if( npc->npc_id >= 0 )
        Recipe_Npc(
            &recipe,
            Configs_Npc(core->configs, npc->npc_id),
            custom->active ? custom : NULL,
            &core->revision->features,
            false);
    want(core, npc->element_id, &recipe);
}

void
GameCore_UpdateChangedNpcModels(
    struct GameCore* core,
    int view,
    struct RsprotInfoOp const* ops,
    int count)
{
    struct RS_EntitySync* const sync = &core->world->sync;
    int const* list;
    int const* listed;
    int most;
    int at = -1;
    int index;

    RS_EntitySync_NpcList(sync, view, (int**)&list, (int**)&listed, &most);
    for( int i = 0; i < count; i++ )
        if( ops[i].kind == RSPROT_OP_SET_EXT )
            at = (int)ops[i].value;
        else if(
            (ops[i].kind == RSPROT_OP_BODY_CUSTOM || ops[i].kind == RSPROT_OP_HEAD_CUSTOM) &&
            at >= 0 && at < *listed && RS_EntitySync_FindNpc(sync, list[at], &index, NULL) )
        {
            struct WorldEntity_NPC const* const npc =
                World_EntityPoolGet(&core->world->root->entities.npc, index);

            if( ops[i].kind == RSPROT_OP_BODY_CUSTOM )
                GameCore_UpdateNpcModel(core, npc);
            else
                GameCore_UpdateActiveNpcHeads(core, npc);
        }
}

/* ---- items ---- */

void
GameCore_UpdateItemModel(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, item->obj_id);
    struct ToriRS_Objtype const* const obj =
        Configs_Obj(core->configs, Recipe_CountedObj(type, item->count));
    bool const note = obj->inventory_model_id <= 0 && obj->cert_template > 0;
    struct SceneRecipe recipe;

    Recipe_GroundObj(
        &recipe,
        obj,
        note ? Configs_Obj(core->configs, obj->cert_template) : NULL,
        item->customised ? item : NULL);
    want(core, item->element_id, &recipe);
}

/* ---- effects ---- */

static void
look_graphic(
    struct GameCore* core,
    int entity,
    int graphic)
{
    struct SceneRecipe recipe;

    if( graphic < 0 )
        return;
    Recipe_Spotanim(&recipe, Configs_Spotanim(core->configs, graphic));
    want(core, entity, &recipe);
}

/* Both are locked until World has its answer. */
struct LateGraphic
{
    int graphic;
    SceneId body;
    SceneId sequence;
};

static struct LateGraphic*
late_graphic(
    struct GameCore* core,
    int graphic,
    int sequence)
{
    struct LateGraphic* late;
    struct SceneRecipe recipe;

    for( int i = 0; i < core->late_graphic_count; i++ )
        if( core->late_graphics[i].graphic == graphic )
            return &core->late_graphics[i];
    if( core->late_graphic_count == core->late_graphic_cap )
    {
        core->late_graphic_cap = core->late_graphic_cap ? core->late_graphic_cap * 2 : 8;
        core->late_graphics = ToriMem_Realloc(
            ToriMem_Session(),
            core->late_graphics,
            (size_t)core->late_graphic_cap * sizeof(*core->late_graphics));
        assert(core->late_graphics);
    }
    Recipe_Spotanim(&recipe, Configs_Spotanim(core->configs, graphic));
    late = &core->late_graphics[core->late_graphic_count++];
    *late = (struct LateGraphic){ .graphic = graphic,
                                  .body = Scene_LockBody(core->scene, &recipe),
                                  .sequence = Scene_Lock(core->scene, SCENE_ANIMATION, sequence) };
    return late;
}

bool
GameCore_FindWornSequence(
    struct GameCore* core,
    int graphic,
    int* sequence)
{
    int const plays = Configs_Spotanim(core->configs, graphic)->seq;
    struct LateGraphic* late;
    bool is_missing;

    *sequence = -1;
    if( plays < 0 )
        return true;
    late = late_graphic(core, graphic, plays);
    is_missing =
        Scene_IsMissing(core->scene, late->body) || Scene_IsMissing(core->scene, late->sequence);
    if( !is_missing &&
        !(Scene_Get(core->scene, late->body) && Scene_Get(core->scene, late->sequence)) )
        return false;
    Scene_Unlock(core->scene, late->body);
    Scene_Unlock(core->scene, late->sequence);
    *late = core->late_graphics[--core->late_graphic_count];
    *sequence = is_missing ? -1 : plays;
    return true;
}

void
GameCore_ForgetLateGraphics(struct GameCore* core)
{
    while( core->late_graphic_count > 0 )
    {
        struct LateGraphic const* const late = &core->late_graphics[--core->late_graphic_count];

        Scene_Unlock(core->scene, late->body);
        Scene_Unlock(core->scene, late->sequence);
    }
}

void
GameCore_UpdateProjectileModel(
    struct GameCore* core,
    struct WorldEntity_Projectile const* projectile)
{
    look_graphic(core, projectile->element_id, projectile->spotanim_id);
}

void
GameCore_UpdateGraphicModel(
    struct GameCore* core,
    struct WorldEntity_Spotanim const* graphic)
{
    look_graphic(core, graphic->element_id, graphic->spotanim_id);
}

void
GameCore_UpdateActorGraphicModels(
    struct GameCore* core,
    struct WorldEntityFacet_EntitySpotanims* worn)
{
    for( int i = 0; i < worn->count; i++ )
    {
        struct WorldEntityFacet_EntitySpotanim* const it = &worn->items[i];

        if( it->id == it->element_spotanim_id )
            continue;
        /* Another graphic is another entity: the old one is not to be seen until the new one is
         * there. */
        if( it->element_id > 0 )
            Looks_Remove(&core->world->looks, it->element_id);
        it->element_id = -1;
        it->element_spotanim_id = it->id;
        /* One without a sequence is not drawn. */
        if( it->id < 0 || Configs_Spotanim(core->configs, it->id)->seq < 0 )
            continue;
        it->element_id = GameWorld_NewId(core->world);
        look_graphic(core, it->element_id, it->id);
        (void)World_SeqSpotanim(core->world->root, it->id); /* asked for now, not when it is due */
    }
}
