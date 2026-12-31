#ifndef V4_TITLE_TITLE_COMPONENTS_H
#define V4_TITLE_TITLE_COMPONENTS_H

/*
 * A part of Title: its components while they are made. They are a tree of their own, which has
 * nothing to do with the interface's. GameCore has v3's builder fill it, by what the revision says
 * (game/title_requests.c), and gives it to Title_SetComponents.
 */
#include "title/title.h"

struct UITreeRoleTable;

/* An empty tree, and room for the sprites that are locked for it. */
void
TitleComponents_Init(
    struct TitleComponents* c,
    int sprite_capacity);
/* Of one that no title has got. The sprites themselves are the caller's. */
void
TitleComponents_Free(struct TitleComponents* c);
/* The tree is filled: finds in it the components that the title shows, moves or writes. They are
 * known by the names that the revision gives them, the fields by what they are. `roles`: the
 * builder's table of these names, which is not wanted any more and is freed. */
void
TitleComponents_FindNodes(
    struct TitleComponents* c,
    struct UITreeRoleTable* roles);

#endif
