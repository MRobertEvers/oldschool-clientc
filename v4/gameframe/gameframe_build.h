#ifndef V4_GAMEFRAME_BUILD_H
#define V4_GAMEFRAME_BUILD_H

/*
 * THE FRAME ROUND THE GAME of a client of 2004, made of what the revision says ([component:] and
 * [layout:fixed]). Its cache has none: the stones, the side icons, the chat box and the map were
 * the client's own.
 *
 * It only makes the nodes. What they do afterwards is Interface's (interface/gameframe.h).
 *
 * v3's builder (engine/uitree_builder/uitree_builder_bake.c) makes the title screen and the
 * interfaces of a cache as well, so it needs v3's host of the scripts and a Scene. This one knows
 * the types of node that these frames have, and refuses another.
 */
struct UIBuilderManifest;
struct UITree;
struct UITreeRoleTable;

/* The slot that `sprite=chrome:<name>` names (enum ToriRSChromeSkinSlot). -1: `sprite` is one of
 * the cache's. */
int
Gameframe_FindChromeSlot(char const* sprite);

struct GameframeBuildInput
{
    struct UIBuilderManifest const* manifest;
    /* Of nodes: every `role=` is in it (engine/uitree_role_load.h). */
    struct UITreeRoleTable const* role_names;
    /* What stands for each of its pictures, says->sprites, in the tree. 0: there is none. */
    int const* sprites;
    int const* chrome_sprites; /* and for the client's own skin, by enum ToriRSChromeSkinSlot */
    int const* fonts;          /* and for says->fonts. -1: there is none */
};

/* Builds the components of the gameframe under `parent` from the revision's manifest. */
void
Gameframe_BuildTree(
    struct UITree* tree,
    int parent,
    struct GameframeBuildInput const* from);

#endif
