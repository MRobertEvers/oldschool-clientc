/* A COPY: v3 has these tables as statics in src/engine/entity_model_build.c (k_recol_hair, _torso,
 * _legs, _feet, _skin, k_recol2d_hair and _torso), and what is changed there has to be changed
 * here. test/modelbuilder_test.c compares every colour with what v3's builder makes. */
#include "recipes/design_colours.h"

#include <assert.h>

/* The first of each is the colour in which the models are made. */
static int const k_hair[] = { 6798, 107,   10283, 16,    4797,  7744,  5799,  4634,  33697, 22433,
                              2983, 54193, 8,     5281,  10438, 3650,  38214, 43691, 200,   571,
                              908,  21830, 28946, 49835, 51526, 43414, 937,   8130,  52114, 30385 };
static int const k_torso[] = { 8741,  12,    64030, 43162, 7735,  8404,  1701,  38430, 24094, 10153,
                               56621, 4783,  1341,  16578, 35003, 25239, 8,     5281,  10438, 3650,
                               38214, 43691, 200,   571,   908,   21830, 28946, 49835, 51526 };
static int const k_legs[] = { 25238, 8742,  12,   64030, 43162, 7735,  8404,  1701,  38430, 24094,
                              10153, 56621, 4783, 1341,  16578, 35003, 8,     5281,  10438, 3650,
                              38214, 43691, 200,  571,   908,   21830, 28946, 49835, 51526 };
static int const k_feet[] = { 4626, 11146, 6439, 12, 4758, 10270 };
static int const k_skin[] = { 4550, 4537,  5681, 5673, 5790,  6806,  8076,
                              4574, 17050, 0,    127,  33715, 47545, 918 };
/* Hair and torso have a second shade. The models have it as another number than the first one here
 * (shade_from), so colour 0 recolours it too. */
static int const k_hair_shade[] = { 6554,  115,   10304, 28,    5702,  7756,  5681,  4510,
                                    33701, 22437, 2859,  54197, 16,    5157,  10446, 3658,
                                    38222, 43571, 472,   580,   784,   21966, 28950, 49839,
                                    51534, 43420, 945,   8144,  52122, 30389 };
static int const k_torso_shade[] = { 9104,  10275, 7595,  3610,  7975,  8526,  918,   38802,
                                     24466, 10145, 58654, 5027,  1457,  16565, 34991, 25486,
                                     24,    5392,  10429, 3673,  38201, 43579, 192,   687,
                                     412,   21821, 28835, 50076, 51517 };

static struct
{
    int const* colours;
    int shade_from; /* 0: it has none */
    int const* shades;
} const k_parts[DESIGN_COLOUR_COUNT] = {
    { k_hair,  55232, k_hair_shade  },
    { k_torso, 9104,  k_torso_shade },
    { k_legs,  0,     0             },
    { k_feet,  0,     0             },
    { k_skin,  0,     0             },
};

int
DesignColours_ListRecolours(
    int const counts[DESIGN_COLOUR_COUNT],
    int const colours[DESIGN_COLOUR_COUNT],
    struct DesignRecolour out[DESIGN_RECOLOURS_MAX])
{
    int count = 0;

    assert(counts);
    assert(colours);
    assert(out);
    for( int part = 0; part < DESIGN_COLOUR_COUNT; part++ )
    {
        int const colour = colours[part];

        if( colour < 0 || colour >= counts[part] )
            continue;
        out[count++] =
            (struct DesignRecolour){ k_parts[part].colours[0], k_parts[part].colours[colour] };
        if( k_parts[part].shade_from )
            out[count++] =
                (struct DesignRecolour){ k_parts[part].shade_from, k_parts[part].shades[colour] };
    }
    return count;
}
