#ifndef V4_SCENE_INTERNAL_H
#define V4_SCENE_INTERNAL_H

/* scene/ alone. */
#include "scene/recipe.h"
#include "scene/scene.h"
#include "task/asyncio.h"

enum
{
    SLOTS_A_PAGE = 1024,
    KEY_ROWS = 1024,
    /* About 1 ms of baking on a slow phone. */
    BAKE_AT_MOST = 8192
};

struct SceneList
{
    SceneId first;
    SceneId last;
};

enum SlotUse
{
    SLOT_FREE,
    SLOT_ASSET,
    SLOT_GROUP,
    SLOT_THING
};

enum LoadState
{
    LOAD_WANTED, /* in Scene::wanted */
    LOAD_RUNS,
    LOAD_ENDED /* without data: the cache has it not */
};

/* What an id stands for. It stays where it is. */
struct SceneSlot
{
    enum SlotUse use;
    /* In the one list it can be in: the free, the wanted, the unlocked, or its group's things. */
    SceneId next;
    SceneId prev;
    /* An asset or a group. */
    bool told;
    bool up;  /* filled; of a group: may be shown */
    int sent; /* parts */
    union
    {
        struct
        {
            enum SceneKind kind;
            int cache_id;               /* of a body: a number made of its recipe */
            struct SceneRecipe* recipe; /* a body's own copy, only its words; else NULL */
            SceneId next_of_row;        /* of its key */
            int locks;
            enum LoadState load;
            bool here;   /* `data` */
            bool coming; /* a texture that is counted in Scene::textures_coming */
            size_t bytes;
            union SceneData data;
        } asset;
        struct
        {
            enum SceneGroup kind;
            struct ToriDraw_Position corner; /* of a still one */
            struct SceneList things;
            bool ended;
            bool shown; /* asked for */
        } group;
        struct
        {
            SceneId group;
            struct ToriDraw_ModelHandle
                model; /* kind NONE: one that shows a body, and none is here yet */
            struct ToriDraw_Position place;
            struct SceneShown* shown; /* NULL: `model` is its own */
            void const* baked;        /* until its group is up. NULL: the renderer bakes it */
        } thing;
    } u;
};

/* A thing that shows a body. */
struct SceneShown
{
    SceneId body; /* locked */
    struct ScenePose as;
    /* Its own vertices, and its own transparency when the body has any; all else is the body's. One
     * block, made when it is first posed. NULL: it shows the body's model itself. */
    struct ToriDraw_Model* posed;
    hsl16_t* colours; /* `posed`'s own, while it is tinted. NULL: the body's */
    /* The sequences that were asked for last, and are locked: the action's, the move's. */
    int sequences[2];
    SceneId animations[2];
};

struct Scene
{
    struct CacheProvider* provider;
    struct SceneRenderer renderer;
    struct SceneMixer mixer;
    struct ToriDraw_Scene* drawn;

    struct SceneSlot** pages;
    int page_count;
    int slot_count; /* ever used, and slot 0 */
    SceneId free;
    SceneId rows[KEY_ROWS]; /* assets, by key */

    /* Textures apart: others wait for them, and they for nobody. So they are not among those that
     * may run at once. */
    struct SceneList wanted_textures;
    int loads_running;
    struct SceneList wanted;
    struct SceneList unlocked; /* the longest first */
    size_t unlocked_bytes;
    size_t keep_bytes;

    /* The part that is on its way to the GPU, whoever it is of; id 0: none. */
    struct
    {
        SceneId id;
        int at;
        struct ScenePart size;
        uint32_t baked;
        bool has_buffer;
    } part;

    bool names_texture[TORIDRAW_TEXTURE_ID_CAPACITY]; /* locked by Scene itself */
    /* How many are not up yet, and not known to be missing. The trigger is primed while there are
     * any. */
    int textures_coming;
    struct ToriRS_Trigger textures_here;
    struct ToriRS_TriggerOwner textures_owner;

    struct SceneFilled
    {
        SceneId* ids;
        int count;
        int cap;
    } filled_models, filled_models_and_sprites; /* since they were asked for */
};

struct SceneSlot*
SceneSlot_Get(
    struct Scene const* s,
    SceneId id);
/* It is the mixer's, and no renderer hears of it. */
static inline bool
SceneKind_IsSound(enum SceneKind kind)
{
    return kind == SCENE_SOUND || kind == SCENE_SONG || kind == SCENE_JINGLE;
}
/* load.c */
void
SceneSong_Free(struct ToriRS_MusicPlayer* song); /* NULL is fine */
size_t
SceneSong_Bytes(struct ToriRS_MusicPlayer const* song);
/* The Load's asset. Tells of it. */
void
Scene_FillAsset(
    struct Scene* s,
    SceneId id,
    union SceneData const* data);
void
Scene_LoadEnded(
    struct Scene* s,
    SceneId id);
void
Scene_LockTexture(
    struct Scene* s,
    int name); /* that a face has; -1: none */
void
Scene_LockTextures(
    struct Scene* s,
    struct ToriDraw_Model const* model);
/* What a renderer bakes it reads from the textures too (how they move, where they have holes): so a
 * model or a still group is not begun before they are there. Then the Task waits for
 * `textures_here`. */
bool
Scene_WaitsForTextures(
    struct Scene const* s,
    SceneId id);
/* Does `piece`, if that is what comes next, and says what does. False: nothing, all is up.
 * LEDGER_NO_KIND: not before the next frame. */
bool
Scene_UploadNext(
    struct Scene* s,
    SceneId id,
    struct ToriRS_Unit* piece);
struct ToriRS_Task*
CreateTask_SceneLoad(
    struct Scene* s,
    SceneId id);
/* All that is not up, the textures first. */
struct ToriRS_Task*
CreateTask_SceneUploadAll(struct Scene* s);
/* body.c. `*made`: the cache has all of it, and `out` is filled. */
struct ToriRS_Task*
CreateTask_SceneMakeBody(
    struct Scene* s,
    SceneId id,
    union SceneData* out,
    bool* made);
/* For pose.c: a thing of a moving group that has nothing to show yet; and what it shows from now
 * on, `model`, which is the caller's (NULL: what it showed, unchanged), at `place`. Returns what it
 * shows. */
SceneId
SceneThing_New(
    struct Scene* s,
    SceneId group);
struct ToriDraw_Model const*
SceneThing_Show(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_Model const* model,
    struct ToriDraw_Position const* place);
/* pose.c. After the renderer was told that it is gone. */
void
SceneShown_Free(
    struct Scene* s,
    struct SceneShown* shown);

#endif
