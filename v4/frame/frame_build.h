#ifndef V4_FRAME_BUILD_H
#define V4_FRAME_BUILD_H

/*
 * THE FRAME ROUND THE GAME of a client of 2004, made of what the revision says ([component:] and
 * [layout:fixed]) with v3's builder. Its cache has none: the stones, the side icons, the chat box
 * and the map were the client's own.
 *
 * It only makes the nodes. What they do afterwards is Interface's (interface/frame.h).
 */
struct CacheProvider;
struct UIBuilderManifest;
struct UITree;
struct UITreeRoleTable;

struct FrameBuildFrom
{
    struct UIBuilderManifest const* says;
    struct CacheProvider* provider;
    struct UITreeRoleTable const* names; /* of nodes */
    /* What stands for each of its pictures, says->sprites, in the tree. 0: there is none. */
    int const* pictures;
};

/* Everything comes under `parent`. */
void
Frame_Build(
    struct UITree* tree,
    int parent,
    struct FrameBuildFrom const* from);

#endif
