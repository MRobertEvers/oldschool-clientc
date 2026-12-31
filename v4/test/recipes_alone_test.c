/*
 * The steps by which something is built, without building it: `make -C v4 test-recipes_alone`. This
 * test answers for Configs. bodies_test builds from them and compares with what v3 makes.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "features/features.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "recipes/recipes.h"
#include "world/entity_npc.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    KIT_HAIR = 0,
    MODEL_HAIR = 200,
    MODEL_NPC = 300
};

struct ToriRS_Idk const*
Configs_Idk(
    struct Configs* c,
    int id)
{
    static int models[1] = { MODEL_HAIR };
    static struct ToriRS_Idk const hair = { .model_ids = models, .model_ids_count = 1 };

    CHECK(id == KIT_HAIR);
    return &hair;
}

struct ToriRS_Objtype const*
Configs_Obj(
    struct Configs* c,
    int id)
{
    CHECK(!"no item is worn here");
    return NULL;
}

/* Is this step with these arguments in the recipe? */
static bool
has_step(
    struct SceneRecipe const* recipe,
    enum ModelBuildStep step,
    ...)
{
    for( int at = 0; at < recipe->count; at += 1 + k_body_step_numbers[recipe->words[at]] )
    {
        bool same = recipe->words[at] == (int)step;
        va_list arguments;

        va_start(arguments, step);
        for( int i = 0; same && i < k_body_step_numbers[step]; i++ )
            same = recipe->words[at + 1 + i] == va_arg(arguments, int);
        va_end(arguments);
        if( same )
            return true;
    }
    return false;
}

static struct SceneRecipe g_recipe;

static void
gives_a_player_the_chosen_colours(void)
{
    static int const counts[5] = { 12, 16, 16, 6, 8 };
    int slots[12] = { 0 };
    int colours[5] = { 1, 0, 0, 0, 0 };
    /* It is no struct that anybody reads here. */
    struct Configs* const configs = (struct Configs*)(void*)&g_recipe;

    slots[8] = Appearance_PackKit(KIT_HAIR);
    Recipe_Player(&g_recipe, configs, counts, slots, colours, 0);
    CHECK(has_step(&g_recipe, STEP_ADD_MODEL, MODEL_HAIR));
    CHECK(has_step(&g_recipe, STEP_REPLACE_COLOUR, 6798, 107));
    colours[0] = 12; /* this revision offers no such colour */
    Recipe_Player(&g_recipe, configs, counts, slots, colours, 0);
    CHECK(!has_step(&g_recipe, STEP_REPLACE_COLOUR, 6798, 8));
    slots[8] = 0;
    Recipe_Player(&g_recipe, configs, counts, slots, colours, 0);
    CHECK(g_recipe.count == 0);
}

static void
puts_the_servers_colours_before_the_types(void)
{
    static struct ToriRS_FeatureTable const features;
    int models[1] = { MODEL_NPC };
    int from[2] = { 10, 11 };
    int to[2] = { 20, 21 };
    int sent[1] = { 99 };
    struct ToriRS_Npctype const type = { .models = models,
                                         .models_count = 1,
                                         .recolors_from = from,
                                         .recolors_to = to,
                                         .recolor_count = 2 };
    struct WorldNpcOverride custom = { .active = true, .recolours = sent, .recolour_count = 1 };

    Recipe_Npc(&g_recipe, &type, NULL, &features, false);
    CHECK(has_step(&g_recipe, STEP_REPLACE_COLOUR, 10, 20));
    Recipe_Npc(&g_recipe, &type, &custom, &features, false);
    CHECK(has_step(&g_recipe, STEP_REPLACE_COLOUR, 10, 99));
    CHECK(has_step(&g_recipe, STEP_REPLACE_COLOUR, 11, 21));
    custom.has_recolour_all = true;
    custom.recolour_all = 65535; /* none */
    Recipe_Npc(&g_recipe, &type, &custom, &features, false);
    CHECK(has_step(&g_recipe, STEP_REPLACE_COLOUR, 10, 99));
    custom.recolour_all = 500;
    Recipe_Npc(&g_recipe, &type, &custom, &features, false);
    CHECK(has_step(&g_recipe, STEP_SET_COLOUR, 500));
    CHECK(!has_step(&g_recipe, STEP_REPLACE_COLOUR, 11, 21));
}

int
main(void)
{
    gives_a_player_the_chosen_colours();
    puts_the_servers_colours_before_the_types();
    printf("recipes_alone: PASS\n");
    return 0;
}
