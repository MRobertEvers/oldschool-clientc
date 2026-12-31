#ifndef V4_RECIPES_DESIGN_COLOURS_H
#define V4_RECIPES_DESIGN_COLOURS_H

/* The colours that a player may choose for hair, torso, legs, feet and skin. A part of the
 * module: recipes.c alone includes it. */

enum
{
    DESIGN_COLOUR_COUNT = 5,
    DESIGN_RECOLOURS_MAX = 7
};

struct DesignRecolour
{
    int from;
    int to;
};

/* The recolours that the chosen `colours` mean for a merged player model, in the order in which
 * they are to be applied. Returns how many. `counts`: how many colours this revision offers for
 * each part (v3: PlayerModel_DesignColourCount); a colour outside of that recolours nothing. */
int
DesignColours_ListRecolours(
    int const counts[DESIGN_COLOUR_COUNT],
    int const colours[DESIGN_COLOUR_COUNT],
    struct DesignRecolour out[DESIGN_RECOLOURS_MAX]);

#endif
