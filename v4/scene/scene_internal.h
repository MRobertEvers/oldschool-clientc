#ifndef V4_SCENE_INTERNAL_H
#define V4_SCENE_INTERNAL_H

/* scene/ alone. */
#include "scene/recipe.h"
#include "scene/scene.h"
#include "task/asyncio.h"

struct Task_SceneUpload;

enum
{
    SLOTS_A_PAGE = 1024,
    KEY_ROWS = 1024,
    /* Vertices: about 1 ms on a slow phone. */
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
    SLOT_THING,
    SLOT_GONE /* nobody's any more: it waits to be freed (struct SceneGone) */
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
    bool told; /* the renderer or the mixer may know it: it has to hear when it goes */
    bool up;   /* filled; of a group: may be shown */
    struct Task_SceneUpload* sender; /* that is at it. NULL: none */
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
            bool shown;       /* asked for */
            int vertex_maker; /* of the vertices that came with its things */
            uint64_t content; /* 0: not known, or a thing of it is gone since */
        } group;
        struct
        {
            SceneId group;
            struct ToriDraw_ModelHandle
                model; /* kind NONE: one that shows a body, and none is here yet */
            struct ToriDraw_Position place;
            struct SceneShown* shown; /* NULL: `model` is its own */
            void const* vertices;     /* that came with it, until its group is up. NULL: none */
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

/* What a reader may still read: it is freed when he has gone past the command `after`. */
struct SceneGone
{
    uint64_t after;
    int models; /* about so many are freed with it: counted by gone.c */
    SceneId id; /* a slot, with all that it has. 0: none */
    enum SlotUse was;
    struct ToriDraw_ModelHandle model; /* kind NONE: none */
    void* block;                       /* NULL: none */
    /* What a thing showed before: the body, which is locked, and how it was posed and coloured. */
    SceneId body; /* 0: none */
    struct ToriDraw_Model* posed;
    hsl16_t* colours;
};

/* The oldest first. */
struct SceneGoneList
{
    struct SceneGone* all;
    int first;
    int end;
    int capacity;
    int models; /* of all of them */
};

struct Scene
{
    struct CacheProvider* provider;
    struct SceneCommands* to_renderer; /* NULL: nobody draws */
    struct MixerCommands* to_mixer;    /* NULL: nobody plays */
    struct SceneNeeds needs;
    uint32_t begins; /* SCENE_BEGIN, counted */
    /* The reader has stopped (commands.h): nothing is written until he has read SCENE_BEGIN. */
    bool asleep;
    struct SceneGoneList gone_drawn;
    struct SceneGoneList gone_played;
    bool frees; /* the Task that frees them is there */
    struct SceneCounts counts;
    struct ToriDraw_Scene* drawn;

    struct SceneSlot** pages;
    int page_count;
    int slot_count; /* ever used, and slot 0 */
    SceneId free;
    SceneId rows[KEY_ROWS]; /* assets, by key */

    /* Textures apart: others wait for them, and they for nobody. So they are not among those that
     * may run at once. */
    struct SceneList wanted_textures;
    /* What is of use at one moment only, sequences and sounds, waits for no bank full of icons
     * either: an attack is over in a second. */
    struct SceneList wanted_now;
    int loads_running; /* of the others */
    int now_running;   /* of wanted_now: as many again */
    struct SceneList wanted;
    struct SceneList unlocked; /* the longest first */
    size_t unlocked_bytes;
    size_t keep_bytes;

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
/* It goes onto a GPU, if there is one. (A model of the cache does not: the interface's are made
 * into vertices with the picture.) */
static inline bool
SceneKind_GoesUp(enum SceneKind kind)
{
    return kind == SCENE_SPRITE || kind == SCENE_FONT || kind == SCENE_TEXTURE;
}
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
/* The Load's asset. False: it is filled only by its CreateTask_SceneUpload. */
bool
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
/* A renderer writes into a zone's vertices what it reads from the textures (where they are, how
 * they move, whether they have holes): so a still group is not begun before they are there. And
 * with a GPU a model of the cache is not filled before that. Then the Task waits for
 * `textures_here`. */
bool
Scene_WaitsForTextures(
    struct Scene const* s,
    SceneId id);
/* It is filled, or on the GPU: and a group is shown, if it is to be. */
void
Scene_ComeUp(
    struct Scene* s,
    SceneId id);
/* An ended group by a command, and it is up with that. */
void
Scene_TellGroup(
    struct Scene* s,
    SceneId id);
/* Its things that have a model: the caller's, from ToriMem_Scene(). With the vertices that came
 * with them, if they are of the maker that is wanted now. */
struct SceneThing*
Scene_ListThings(
    struct Scene const* s,
    SceneId group,
    int* count);
/* scene.c. Nobody has read for a long time (commands.h). */
void
Scene_FallAsleep(struct Scene* s);
/* gone.c. Of `gone` all but `after` and `models` is said. It is freed when the renderer has gone
 * past the last command that was written; or now, if he has. */
void
Scene_LetGo(
    struct Scene* s,
    struct SceneGone gone);
/* The same of an asset of the mixer's. */
void
Scene_LetSoundGo(
    struct Scene* s,
    SceneId id);
bool
Scene_CanFree(struct Scene const* s);
/* All of it, read or not. */
void
Scene_FreeAllGone(struct Scene* s);
struct ToriRS_Task*
CreateTask_SceneFree(struct Scene* s);
/* scene.c, for gone.c: a slot and all that it has. */
void
SceneSlot_Free(
    struct Scene* s,
    SceneId id,
    enum SlotUse was);
/* upload.c. What it is at has gone. */
void
SceneUpload_TakeBack(struct Task_SceneUpload* sender);
/* A thing of its group has. */
void
SceneUpload_StrikeOut(
    struct Task_SceneUpload* sender,
    SceneId thing);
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
/* pose.c. What a thing showed before: the body is unlocked. */
void
ScenePosed_Free(
    struct Scene* s,
    SceneId body,
    struct ToriDraw_Model* posed,
    hsl16_t* colours);
void
SceneShown_Free(
    struct Scene* s,
    struct SceneShown* shown);

#endif
