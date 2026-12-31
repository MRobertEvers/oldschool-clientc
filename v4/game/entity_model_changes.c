#include "game/entity_model_changes.h"

#include "configs/configs.h"
#include "engine/entity_model_build.h"
#include "engine/player_appearance.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "recipes/recipes.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "streams/rsprot_info.h"
#include "world/actor_changes.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

static void
request_model(
    struct GameCore* core,
    int entity,
    struct SceneRecipe const* recipe)
{
    GameCore_SetEntityModel(core, entity, Scene_LockRecipe(core->scene, recipe));
}

/* ---- players ---- */

/* An action that plays now may put something in his hands, over what he wears there. */
static bool
is_action_playing(struct WorldEntityFacet_Animation const* anim)
{
    return anim->primary.anim_id > 0 && anim->primary.delay == 0;
}

static void
apply_sequence_items(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    int slots[12])
{
    struct ConfigsSeq const* sequence;

    if( !is_action_playing(&player->animation) )
        return;
    sequence = Configs_Seq(core->configs, player->animation.primary.anim_id);
    if( sequence->held_right >= 0 )
        slots[3] = Appearance_FromCacheValue(sequence->held_right);
    if( sequence->held_left >= 0 )
        slots[5] = Appearance_FromCacheValue(sequence->held_left);
}

void
GameCore_GetDesignColourCounts(
    struct GameCore const* core,
    int counts[5])
{
    for( int part = 0; part < 5; part++ )
        counts[part] = PlayerModel_DesignColourCount(Configs_Provider(core->configs), part);
}

static void
make_player_recipe(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct SceneRecipe* recipe)
{
    int slots[12];
    int counts[5];

    GameCore_GetDesignColourCounts(core, counts);
    memcpy(slots, player->appearance.slots, sizeof(slots));
    apply_sequence_items(core, player, slots);
    Recipe_Player(recipe, core->configs, counts, slots, player->appearance.colors, player->gender);
}

/* Npcs that the server made mirrors of the player. */
static void
request_mirror_npc_models(struct GameCore* core)
{
    struct WorldEntity_NPC const* npc;

    for( int at = -1; (npc = GameWorld_NextNpc(core->world, &at)); )
        if( GameWorld_GetNpcBodyOverride(core->world, npc)->mirror )
            GameCore_UpdateNpcModel(core, npc);
}

void
GameCore_UpdatePlayerModel(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    int npc)
{
    struct SceneRecipe recipe = { .count = 0 };

    assert(player);
    GameWorld_SetPlayerFootprint(
        core->world,
        player->element_id,
        player->transmog_npc_id >= 0 &&
                Configs_Npc(core->configs, player->transmog_npc_id)->size > 1
            ? Configs_Npc(core->configs, player->transmog_npc_id)->size
            : 1);
    if( player->transmog_npc_id < 0 )
        make_player_recipe(core, player, &recipe);
    else if( npc >= 0 )
        Recipe_Npc(&recipe, Configs_Npc(core->configs, npc), NULL, &core->rules.features, true);
    request_model(core, player->element_id, &recipe);
    if( player == GameWorld_LocalPlayer(core->world) )
        request_mirror_npc_models(core);
}

/* ---- hands ---- */

struct SequenceItems
{
    int pid;
    int sequence;
    bool filled;
};

void
GameCore_AddSequenceItems(
    struct GameCore* core,
    int pid,
    int sequence)
{
    struct ConfigsSeq const* const type =
        sequence > 0 ? Configs_Seq(core->configs, sequence) : NULL;

    if( !type || (type->held_right < 0 && type->held_left < 0) )
        return;
    if( core->sequence_item_count == core->sequence_item_capacity )
    {
        core->sequence_item_capacity =
            core->sequence_item_capacity ? core->sequence_item_capacity * 2 : 8;
        core->sequence_items = ToriMem_Realloc(
            ToriMem_Session(),
            core->sequence_items,
            (size_t)core->sequence_item_capacity * sizeof(*core->sequence_items));
        assert(core->sequence_items);
    }
    core->sequence_items[core->sequence_item_count++] =
        (struct SequenceItems){ .pid = pid, .sequence = sequence };
}

/* World begins an action after its delay, and ends it, and says neither. */
void
GameCore_StepSequenceItems(struct GameCore* core)
{
    for( int i = core->sequence_item_count - 1; i >= 0; i-- )
    {
        struct SequenceItems* const h = &core->sequence_items[i];
        struct WorldEntity_Player const* const player = GameWorld_FindPlayer(core->world, h->pid);
        struct WorldEntityFacet_Animation const* anim;
        bool given;

        anim = player ? &player->animation : NULL;
        given = anim && anim->primary.anim_id == h->sequence;
        if( player && h->filled != (given && is_action_playing(anim)) )
        {
            h->filled = !h->filled;
            if( player->transmog_npc_id < 0 )
                GameCore_UpdatePlayerModel(core, player, -1);
        }
        if( !given && !(anim && anim->pending_set && anim->pending_anim_id == h->sequence) )
            core->sequence_items[i] = core->sequence_items[--core->sequence_item_count];
    }
}

/* ---- npcs ---- */

/* What a body of this type wears when nothing is said: of each part the first kit that may be
 * chosen. */
static void
find_default_kits(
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
make_npc_player_recipe(
    struct GameCore* core,
    struct WorldNpcOverride const* custom,
    struct SceneRecipe* recipe)
{
    int kits[PLAYER_APPEARANCE_PARTS];
    int slots[12];
    int colours[5];
    int counts[5];

    GameCore_GetDesignColourCounts(core, counts);
    find_default_kits(core, custom->body_type, kits);
    Recipe_ResolveNpcAppearance(custom, kits, slots, colours);
    Recipe_Player(recipe, core->configs, counts, slots, colours, custom->body_type);
}

void
GameCore_UpdateNpcModel(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct WorldNpcOverride const* const custom = GameWorld_GetNpcBodyOverride(core->world, npc);
    struct SceneRecipe recipe = { .count = 0 };

    if( custom->active && custom->mirror )
    {
        struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

        if( player )
            make_player_recipe(core, player, &recipe);
    }
    else if( custom->active && custom->player )
        make_npc_player_recipe(core, custom, &recipe);
    else if( npc->npc_id >= 0 )
        Recipe_Npc(
            &recipe,
            Configs_Npc(core->configs, npc->npc_id),
            custom->active ? custom : NULL,
            &core->rules.features,
            false);
    request_model(core, npc->element_id, &recipe);
}

/* ---- items ---- */

void
GameCore_UpdateItemModel(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, item->obj_id);
    struct ToriRS_Objtype const* const obj =
        Configs_Obj(core->configs, Recipe_GetStackedObj(type, item->count));
    bool const note = obj->inventory_model_id <= 0 && obj->cert_template > 0;
    struct SceneRecipe recipe;

    Recipe_GroundObj(
        &recipe,
        obj,
        note ? Configs_Obj(core->configs, obj->cert_template) : NULL,
        item->customised ? item : NULL);
    request_model(core, item->element_id, &recipe);
}

/* ---- effects ---- */

static void
request_spotanim_model(
    struct GameCore* core,
    int entity,
    int graphic)
{
    struct SceneRecipe recipe;

    if( graphic < 0 )
        return;
    Recipe_Spotanim(&recipe, Configs_Spotanim(core->configs, graphic));
    request_model(core, entity, &recipe);
}

/* Both are locked until World has its answer. */
struct PendingSpotanim
{
    int graphic;
    SceneId shared_model;
    SceneId sequence;
};

static struct PendingSpotanim*
get_pending_spotanim(
    struct GameCore* core,
    int graphic,
    int sequence)
{
    struct PendingSpotanim* late;
    struct SceneRecipe recipe;

    for( int i = 0; i < core->pending_spotanim_count; i++ )
        if( core->pending_spotanims[i].graphic == graphic )
            return &core->pending_spotanims[i];
    if( core->pending_spotanim_count == core->pending_spotanim_capacity )
    {
        core->pending_spotanim_capacity =
            core->pending_spotanim_capacity ? core->pending_spotanim_capacity * 2 : 8;
        core->pending_spotanims = ToriMem_Realloc(
            ToriMem_Session(),
            core->pending_spotanims,
            (size_t)core->pending_spotanim_capacity * sizeof(*core->pending_spotanims));
        assert(core->pending_spotanims);
    }
    Recipe_Spotanim(&recipe, Configs_Spotanim(core->configs, graphic));
    late = &core->pending_spotanims[core->pending_spotanim_count++];
    *late = (struct PendingSpotanim){ .graphic = graphic,
                                      .shared_model = Scene_LockRecipe(core->scene, &recipe),
                                      .sequence =
                                          Scene_LockAsset(core->scene, SCENE_ANIMATION, sequence) };
    return late;
}

bool
GameCore_FindSpotanimSequence(
    struct GameCore* core,
    int graphic,
    int* sequence)
{
    int const plays = Configs_Spotanim(core->configs, graphic)->seq;
    struct PendingSpotanim* late;
    bool is_missing;

    *sequence = -1;
    if( plays < 0 )
        return true;
    late = get_pending_spotanim(core, graphic, plays);
    is_missing = Scene_IsMissing(core->scene, late->shared_model) ||
                 Scene_IsMissing(core->scene, late->sequence);
    if( !is_missing && !(Scene_GetAsset(core->scene, late->shared_model) &&
                         Scene_GetAsset(core->scene, late->sequence)) )
        return false;
    Scene_UnlockAsset(core->scene, late->shared_model);
    Scene_UnlockAsset(core->scene, late->sequence);
    *late = core->pending_spotanims[--core->pending_spotanim_count];
    *sequence = is_missing ? -1 : plays;
    return true;
}

void
GameCore_ClearPendingSpotanims(struct GameCore* core)
{
    while( core->pending_spotanim_count > 0 )
    {
        struct PendingSpotanim const* const late =
            &core->pending_spotanims[--core->pending_spotanim_count];

        Scene_UnlockAsset(core->scene, late->shared_model);
        Scene_UnlockAsset(core->scene, late->sequence);
    }
}

void
GameCore_UpdateProjectileModel(
    struct GameCore* core,
    struct WorldEntity_Projectile const* projectile)
{
    request_spotanim_model(core, projectile->element_id, projectile->spotanim_id);
}

void
GameCore_UpdateSpotanimModel(
    struct GameCore* core,
    struct WorldEntity_Spotanim const* graphic)
{
    request_spotanim_model(core, graphic->element_id, graphic->spotanim_id);
}

void
GameCore_UpdateActorSpotanimModels(
    struct GameCore* core,
    bool npc,
    int at)
{
    int worn;
    int graphic;

    while( GameWorld_NextGraphicWithoutEntityId(core->world, npc, at, &worn, &graphic) )
        /* One without a sequence is not drawn. */
        if( Configs_Spotanim(core->configs, graphic)->seq >= 0 )
            request_spotanim_model(
                core, GameWorld_AssignGraphicEntityId(core->world, npc, at, worn), graphic);
}
