/* Each says what v3's own builder of the same thing does, in its order; they are named. */
#include "recipes/recipes.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "features/features.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "recipes/design_colours.h"
#include "toridraw_types.h"
#include "world/entity_npc.h"
#include "world/entity_objstack.h"

#include <assert.h>
#include <rscache.h>
#include <stdarg.h>
#include <string.h>

static void
add_step(
    struct SceneRecipe* r,
    enum ModelBuildStep what,
    ...)
{
    va_list numbers;

    assert(r->count + 1 + k_body_step_numbers[what] <= SCENE_RECIPE_WORDS);
    r->words[r->count++] = (int)what;
    va_start(numbers, what);
    for( int i = 0; i < k_body_step_numbers[what]; i++ )
        r->words[r->count++] = va_arg(numbers, int);
    va_end(numbers);
    r->is_icon |= what == STEP_ICON;
}

static void
begin_recipe(struct SceneRecipe* r)
{
    assert(r);
    r->count = 0;
    r->is_icon = false;
}

static void
add_models(
    struct SceneRecipe* r,
    int const* models,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( models[i] >= 0 )
            add_step(r, STEP_ADD_MODEL, models[i]);
}

static void
add_scale(
    struct SceneRecipe* r,
    enum ModelBuildStep what,
    int x,
    int z,
    int height)
{
    if( x != 128 || z != 128 || height != 128 )
        add_step(r, what, x, z, height);
}

/* ---- npcs ---- */

/* The one colour of all faces: what the server said, of which 65535 is none, or else the type's
 * (rev-242 deob class454.method10217). -1: none. */
static int
get_colour_of_all(
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom)
{
    if( !custom->active || !custom->has_recolour_all )
        return type->has_recolor_all ? type->recolor_all : -1;
    return (custom->recolour_all & 0xffff) == 0xffff ? -1 : custom->recolour_all & 0xffff;
}

/* Index for index what the server said in the place of the type's; one colour goes before all. */
static void
add_npc_colours(
    struct SceneRecipe* r,
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom)
{
    int const all = get_colour_of_all(type, custom);
    int const recolours = custom->active ? custom->recolour_count : 0;
    int const retextures = custom->active ? custom->retexture_count : 0;

    if( all >= 0 )
        add_step(r, STEP_SET_COLOUR, all);
    for( int i = 0; all < 0 && i < type->recolor_count; i++ )
        add_step(
            r,
            STEP_REPLACE_COLOUR,
            type->recolors_from[i],
            i < recolours ? custom->recolours[i] : type->recolors_to[i]);
    for( int i = 0; i < type->retexture_count; i++ )
        add_step(
            r,
            STEP_REPLACE_TEXTURE,
            type->retextures_from[i],
            i < retextures ? custom->retextures[i] : type->retextures_to[i]);
}

static struct WorldNpcOverride const k_no_override;

/* app_world_build_npc_model, app_world_build_npc_override_model */
void
Recipe_Npc(
    struct SceneRecipe* out,
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom,
    struct ToriRS_FeatureTable const* features,
    bool for_player)
{
    int flags = 0;

    begin_recipe(out);
    assert(type);
    assert(features);
    if( !custom )
        custom = &k_no_override;
    assert(!custom->player);
    assert(!custom->mirror);
    if( custom->models_sent )
        add_models(out, custom->models, custom->model_count);
    else
        add_models(out, type->models, type->models_count);
    if( out->count == 0 )
        return;
    add_step(out, STEP_MERGE, 0);
    add_npc_colours(out, type, custom);
    add_scale(out, STEP_SCALE_AFTER_POSE, type->width_scale, type->width_scale, type->height_scale);
    if( features->npc_light_uses_type_ambient_contrast )
        add_step(out, STEP_LIGHT, 1, type->contrast, type->ambient);
    else
        add_step(out, STEP_LIGHT, 1, 0, 0);
    add_step(out, STEP_SET_REST_POSE);
    if( type->zbuffer_model )
        flags |= TORIDRAW_MODEL_FLAG_ZBUFFER | TORIDRAW_MODEL_FLAG_NO_FACE_PRIORITY;
    if( type->zbuf_off || for_player )
        flags |= TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS;
    if( flags )
        add_step(out, STEP_FLAGS, flags);
}

/* UITreeSceneBridge_EnsureNpcHead, _EnsureNpcHeadCustom */
void
Recipe_NpcHead(
    struct SceneRecipe* out,
    struct ToriRS_Npctype const* type,
    struct WorldNpcOverride const* custom)
{
    begin_recipe(out);
    assert(type);
    if( !custom )
        custom = &k_no_override;
    if( custom->models_sent )
        add_models(out, custom->models, custom->model_count);
    else
        add_models(out, type->heads, type->heads_count);
    if( out->count == 0 )
        return;
    add_step(out, STEP_MERGE, 1);
    add_npc_colours(out, type, custom);
    add_step(out, STEP_SET_REST_POSE);
    add_step(out, STEP_LIGHT, 0, 0, 0);
}

/* ---- players ---- */

enum
{
    PLAYER_MODELS_MAX = 16 /* v3 merges no more than these, and leaves the rest out */
};

/* A model of a kit or a worn obj, recoloured as its type says. False: the limit is reached. */
static bool
add_worn_model(
    struct SceneRecipe* r,
    int model,
    int const* from,
    int const* to,
    int colours,
    int* model_count)
{
    if( ++*model_count > PLAYER_MODELS_MAX )
        return false;
    add_step(r, STEP_ADD_MODEL, model);
    for( int i = 0; i < colours; i++ )
        if( from[i] != 0 || to[i] != 0 )
            add_step(r, STEP_REPLACE_COLOUR, from[i], to[i]);
    return true;
}

/* The models of one appearance slot: a kit or a worn obj. `only_head`: those of the chathead, which
 * the types list apart from the body's. */
static bool
add_slot_models(
    struct SceneRecipe* r,
    struct Configs* configs,
    int slot,
    bool woman,
    bool only_head,
    int* model_count)
{
    if( Appearance_SlotKind(slot) == APPEARANCE_SLOT_KIT )
    {
        struct ToriRS_Idk const* const kit = Configs_Idk(configs, Appearance_SlotKit(slot));
        int const count = only_head ? 10 : kit->model_ids_count;

        for( int i = 0; i < count; i++ )
        {
            int const model = only_head ? kit->heads[i] : kit->model_ids[i];

            /* As a head 0 means none; as a body model it is one. */
            if( model >= (only_head ? 1 : 0) &&
                !add_worn_model(r, model, kit->recolors_from, kit->recolors_to, 10, model_count) )
                return false;
        }
    }
    else if( Appearance_SlotKind(slot) == APPEARANCE_SLOT_OBJ )
    {
        struct ToriRS_Objtype const* const obj = Configs_Obj(configs, Appearance_SlotObj(slot));
        int const body[] = { woman ? obj->womanwear : obj->manwear,
                             woman ? obj->womanwear2 : obj->manwear2,
                             woman ? obj->womanwear3 : obj->manwear3 };
        int const face[] = { woman ? obj->womanhead : obj->manhead,
                             woman ? obj->womanhead2 : obj->manhead2 };

        for( int i = 0; i < (only_head ? 2 : 3); i++ )
        {
            int const model = only_head ? face[i] : body[i];

            if( model >= 0 && !add_worn_model(
                                  r,
                                  model,
                                  obj->recolors_from,
                                  obj->recolors_to,
                                  obj->recolor_count,
                                  model_count) )
                return false;
        }
    }
    return true;
}

/* The models of all slots, merged, in the colours that the player chose, as in
 * PlayerModel_BuildFromAppearance and PlayerHeadModel_BuildFromAppearance. False: they wear
 * nothing, and there is nothing to draw. */
static bool
add_player_models(
    struct SceneRecipe* r,
    struct Configs* configs,
    int const colour_counts[DESIGN_COLOUR_COUNT],
    int const slots[12],
    int const colours[DESIGN_COLOUR_COUNT],
    int gender,
    bool only_head)
{
    struct DesignRecolour recolours[DESIGN_RECOLOURS_MAX];
    int count;
    int model_count = 0;

    begin_recipe(r);
    assert(configs);
    assert(colour_counts);
    assert(slots);
    assert(colours);
    for( int i = 0; i < 12; i++ )
        if( !add_slot_models(r, configs, slots[i], gender == 1, only_head, &model_count) )
            break;
    if( model_count == 0 )
        return false;
    add_step(r, STEP_MERGE, 1);
    count = DesignColours_ListRecolours(colour_counts, colours, recolours);
    for( int i = 0; i < count; i++ )
        add_step(r, STEP_REPLACE_COLOUR, recolours[i].from, recolours[i].to);
    return true;
}

void
Recipe_Player(
    struct SceneRecipe* out,
    struct Configs* configs,
    int const colour_counts[5],
    int const slots[12],
    int const colours[5],
    int gender)
{
    if( !add_player_models(out, configs, colour_counts, slots, colours, gender, false) )
        return;
    add_step(out, STEP_LIGHT, 1, 0, 0);
    add_step(out, STEP_SET_REST_POSE);
    add_step(out, STEP_FLAGS, TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS);
}

/* UITreeSceneBridge_EnsurePlayerHead */
void
Recipe_PlayerHead(
    struct SceneRecipe* out,
    struct Configs* configs,
    int const colour_counts[5],
    int const slots[12],
    int const colours[5],
    int gender,
    struct ToriRS_FeatureTable const* features)
{
    assert(features);
    if( !add_player_models(out, configs, colour_counts, slots, colours, gender, true) )
        return;
    add_step(out, STEP_SET_REST_POSE);
    if( features->player_head_light_ambient )
        add_step(out, STEP_LIGHT_HEAD, features->player_head_light_ambient);
    else
        add_step(out, STEP_LIGHT, 0, 0, 0);
}

/* Where each body part of a design is worn (Statics.method8884, class389.field4882). */
static int const k_slot_of_kit[7] = { 8, 11, 4, 6, 9, 7, 10 };

/* app_world_build_npc_body. The list is of kits (id + 256) and worn objs (id + 2048). */
void
Recipe_ResolveNpcAppearance(
    struct WorldNpcOverride const* custom,
    int const kits[7],
    int slots[12],
    int colours[5])
{
    assert(custom);
    assert(custom->player);
    assert(kits);
    assert(slots);
    assert(colours);
    memset(slots, 0, 12 * sizeof(*slots));
    for( int i = 0; custom->models_sent && i < 12 && i < custom->model_count; i++ )
    {
        int const v = custom->models[i];

        if( v >= 2048 && v - 2048 <= 0xffff )
            slots[i] = Appearance_PackObj(v - 2048);
        else if( v >= 256 && v < 2048 )
            slots[i] = Appearance_PackKit(v - 256);
    }
    for( int part = 0; !custom->models_sent && part < 7; part++ )
        if( kits[part] >= 0 )
            slots[k_slot_of_kit[part]] = Appearance_PackKit(kits[part]);
    for( int i = 0; i < 5; i++ )
        colours[i] = i < custom->recolour_count ? custom->recolours[i] : 0;
}

/* ---- locs: world_scenery.u.c ---- */

/* scenery_loc_model_ids. A type without a list of shapes is a centrepiece and nothing else. */
static void
add_loc_models(
    struct SceneRecipe* r,
    struct ToriRS_Location const* type,
    int shape)
{
    int left = 10;

    if( !type->models || (!type->shapes && shape != RSCACHE_LOC_SHAPE_SCENERY) )
        return;
    for( int i = 0; i < (type->shapes ? type->shapes_and_model_count : 1); i++ )
        for( int j = 0;
             (!type->shapes || type->shapes[i] == shape) && j < type->lengths[i] && left > 0;
             j++, left-- )
            add_step(r, STEP_ADD_MODEL, type->models[i][j]);
}

/* A pair of small numbers names two textures: the oldest caches have them in one list. */
static void
add_loc_colours(
    struct SceneRecipe* r,
    struct ToriRS_Location const* type)
{
    for( int i = 0; i < type->recolor_count; i++ )
        add_step(
            r,
            type->recolors_from[i] <= 50 && type->recolors_to[i] <= 50 ? STEP_REPLACE_TEXTURE
                                                                       : STEP_REPLACE_COLOUR,
            type->recolors_from[i],
            type->recolors_to[i]);
    for( int i = 0; i < type->retexture_count; i++ )
        add_step(r, STEP_REPLACE_TEXTURE, type->retextures_from[i], type->retextures_to[i]);
}

struct LocShape
{
    int shape; /* that it has models for */
    int turn;  /* quarters */
    bool mirrored;
    int yaw;
};

static struct LocShape
resolve_loc_shape(
    int shape,
    int angle,
    int half)
{
    struct LocShape s = { .shape = shape, .turn = angle & 3 };
    /* Of a decoration: on the other side of the wall. */
    bool const inside = shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_INSIDE ||
                        (shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE && half == 1);

    if( shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES )
    {
        s.mirrored = half == 0;
        s.turn += half;
    }
    else if(
        shape >= RSCACHE_LOC_SHAPE_WALL_DECOR_INSIDE &&
        shape <= RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE )
    {
        s.shape = RSCACHE_LOC_SHAPE_WALL_DECOR_INSIDE;
        s.yaw = shape >= RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_OUTSIDE ? 256 : 0;
        s.turn += inside ? 2 : 0;
    }
    else if( shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL )
    {
        s.shape = RSCACHE_LOC_SHAPE_SCENERY;
        s.yaw = 256;
    }
    s.turn &= 3;
    return s;
}

/* A turn is x' = z, z' = -x: the size and the place that, turned so often, are these (v3's
 * world_builder_prerotate_placement). */
static void
turn_placement_back(
    int turns,
    int* size_x,
    int* size_z,
    int* move_x,
    int* move_z)
{
    for( int i = 0; i < (turns & 3); i++ )
    {
        int const x = -*move_z;
        int const size = *size_z;

        *move_z = *move_x;
        *move_x = x;
        *size_z = *size_x;
        *size_x = size;
    }
}

bool
Recipe_Loc(
    struct SceneRecipe* out,
    struct ToriRS_Location const* type,
    int shape,
    int angle,
    int half,
    bool moves,
    int* out_yaw)
{
    struct LocShape s = resolve_loc_shape(shape, angle, half);
    int size_x;
    int size_z;
    int move_x;
    int move_z;
    int posed_turn = 0;

    begin_recipe(out);
    assert(type);
    assert(out_yaw);
    assert(
        half == 0 || (half == 1 && (shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES ||
                                    shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE)));
    add_loc_models(out, type, s.shape);
    if( out->count == 0 )
        return false;
    size_x = type->resize_x;
    size_z = type->resize_z;
    move_x = type->offset_x;
    move_z = type->offset_z;
    /* A roof does not play its sequence. */
    if( shape >= RSCACHE_LOC_SHAPE_ROOF_SLOPED &&
        shape <= RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_HARD_OUTER_CORNER )
        moves = false;
    /* Its frames are of the model as it was drawn: a centrepiece is turned after each pose, all
     * else is placed turned, and then its size and place are given for a model that is not
     * turned. */
    if( moves && s.shape == RSCACHE_LOC_SHAPE_SCENERY )
        posed_turn = s.turn;
    else if( moves )
    {
        turn_placement_back(s.turn, &size_x, &size_z, &move_x, &move_z);
        s.yaw += 512 * s.turn;
    }
    if( moves )
        s.turn = 0;

    add_step(out, STEP_MERGE, 0);
    add_loc_colours(out, type);
    if( (type->mirrored != 0) != s.mirrored )
        add_step(out, STEP_MIRROR);
    if( s.turn )
        add_step(out, STEP_ROTATE, s.turn);
    add_scale(out, STEP_SCALE, size_x, size_z, type->resize_height);
    if( move_x || type->offset_y || move_z )
        add_step(out, STEP_MOVE, move_x, type->offset_y, move_z);
    if( posed_turn )
        add_step(out, STEP_ROTATE_AFTER_POSE, posed_turn);
    if( moves )
        add_step(out, STEP_SET_REST_POSE);
    add_step(out, STEP_LIGHT, 0, type->contrast, type->ambient);
    *out_yaw = s.yaw;
    return true;
}

/* ---- objs ---- */

/* bridge_resolve_count_variant */
int
Recipe_GetStackedObj(
    struct ToriRS_Objtype const* type,
    int count)
{
    int pile = 0;

    assert(type);
    for( int i = 0; count > 1 && i < 10; i++ )
        if( type->count_co[i] != 0 && count >= type->count_co[i] )
            pile = type->count_obj[i];
    return pile > 0 ? pile : type->id;
}

/* app_obj_stack_build_model, app_obj_stack_build_custom_model. It is as large as its model, and
 * textures are only changed of one that the server changed: v3 has it so. */
void
Recipe_GroundObj(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj,
    struct ToriRS_Objtype const* paper,
    struct WorldEntity_ObjStack const* custom)
{
    struct ToriRS_Objtype const* const shape = paper ? paper : obj;
    int const model =
        custom && custom->custom_model > -1 ? custom->custom_model : shape->inventory_model_id;

    begin_recipe(out);
    assert(obj);
    assert(!custom || custom->customised);
    if( model <= 0 )
        return;
    add_step(out, STEP_ADD_MODEL, model);
    if( custom && custom->custom_tint != -1 )
        add_step(out, STEP_SET_COLOUR, custom->custom_tint);
    for( int i = 0; i < shape->recolor_count; i++ )
    {
        bool const said =
            custom && i < WORLD_OBJSTACK_CUSTOM_SLOTS && custom->custom_recol_mask >> i & 1u;

        add_step(
            out,
            STEP_REPLACE_COLOUR,
            shape->recolors_from[i],
            said ? custom->custom_recol[i] : shape->recolors_to[i]);
    }
    for( int i = 0; custom && i < shape->retexture_count; i++ )
    {
        bool const said = i < WORLD_OBJSTACK_CUSTOM_SLOTS && custom->custom_retex_mask >> i & 1u;

        add_step(
            out,
            STEP_REPLACE_TEXTURE,
            shape->retextures_from[i],
            said ? custom->custom_retex[i] : shape->retextures_to[i]);
    }
    add_step(out, STEP_LIGHT, 0, obj->contrast, obj->ambient);
}

static void
add_scaled_obj(
    struct SceneRecipe* r,
    struct ToriRS_Objtype const* obj)
{
    add_step(r, STEP_ADD_MODEL, obj->inventory_model_id);
    add_scale(r, STEP_SCALE, obj->resize_x, obj->resize_z, obj->resize_y);
    for( int i = 0; i < obj->recolor_count; i++ )
        add_step(r, STEP_REPLACE_COLOUR, obj->recolors_from[i], obj->recolors_to[i]);
}

/* UITreeSceneBridge_EnsureObjModel */
void
Recipe_ObjModel(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj)
{
    begin_recipe(out);
    assert(obj);
    if( obj->inventory_model_id <= 0 )
        return;
    add_scaled_obj(out, obj);
    add_step(out, STEP_SET_REST_POSE);
    add_step(out, STEP_LIGHT, 0, obj->contrast, obj->ambient);
}

/* bridge_rasterize_obj_icon */
static void
add_icon(
    struct SceneRecipe* r,
    struct ToriRS_Objtype const* obj,
    int zoom,
    enum SceneIconBorder border)
{
    add_scaled_obj(r, obj);
    add_step(r, STEP_LIGHT, 0, obj->contrast, obj->ambient);
    /* From further away, so that the white line has room. */
    add_step(
        r,
        STEP_ICON,
        border == SCENE_ICON_WHITE ? zoom * 104 / 100 : zoom,
        obj->xan2d,
        obj->yan2d,
        obj->zan2d,
        obj->offset_x2d,
        obj->offset_y2d,
        (int)border);
}

bool
Recipe_ObjIcon(
    struct SceneRecipe* out,
    struct ToriRS_Objtype const* obj,
    struct ToriRS_Objtype const* paper,
    enum SceneIconBorder border)
{
    int zoom;

    begin_recipe(out);
    assert(obj);
    if( obj->inventory_model_id <= 0 || (paper && paper->inventory_model_id <= 0) )
        return false;
    zoom = obj->zoom2d > 0 ? obj->zoom2d : 2000;
    if( paper )
    {
        add_icon(out, obj, zoom * 3 / 2, SCENE_ICON_BLACK);
        obj = paper;
        zoom = obj->zoom2d > 0 ? obj->zoom2d : 2000;
    }
    add_icon(out, obj, zoom, border);
    return true;
}

/* ---- graphics: app_world_build_spotanim_model ---- */

void
Recipe_PluginObject(
    struct SceneRecipe* out,
    int model,
    struct ToriRS_Spotanimtype const* type,
    struct RecipeColours const* own)
{
    begin_recipe(out);
    assert(own);
    model = type ? type->model : model;
    if( model < 0 )
        return;
    add_step(out, STEP_ADD_MODEL, model);
    for( int i = 0; type && i < type->recol_count; i++ )
        add_step(out, STEP_REPLACE_COLOUR, type->recol_s[i], type->recol_d[i]);
    for( int i = 0; type && i < type->retex_count; i++ )
        add_step(out, STEP_REPLACE_TEXTURE, type->retex_s[i], type->retex_d[i]);
    for( int i = 0; i < own->colour_count; i++ )
        add_step(out, STEP_REPLACE_COLOUR, own->replaced_colours[i], own->new_colours[i]);
    if( type )
        add_scale(out, STEP_SCALE_AFTER_POSE, type->resizeh, type->resizeh, type->resizev);
    if( type && type->angle )
        add_step(out, STEP_ROTATE_AFTER_POSE, type->angle / 90);
    add_step(
        out,
        STEP_LIGHT,
        1,
        own->contrast + (type ? type->contrast : 0),
        own->ambient + (type ? type->ambient : 0));
    add_step(out, STEP_SET_REST_POSE);
}

void
Recipe_Spotanim(
    struct SceneRecipe* out,
    struct ToriRS_Spotanimtype const* type)
{
    assert(type);
    Recipe_PluginObject(out, -1, type, &(struct RecipeColours){ 0 });
}
