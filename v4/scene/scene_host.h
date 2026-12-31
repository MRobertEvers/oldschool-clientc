#ifndef V4_SCENE_HOST_H
#define V4_SCENE_HOST_H

/*
 * What Scene tells the renderer and the mixer: two tables, and nothing else goes to them.
 *
 * Whoever is called acts at once or writes it down, and never calls back. NULL in a table: it does
 * not care. What is handed over is good until removed() of its id, or of a group's things
 * group_drop(), or cleared(), has returned: who keeps a pointer lets it go in that call.
 *
 * Assets, groups and the things in groups have their ids from one row. A freed one is used again.
 */

#include "audio/torirs_audio.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriRS_MusicPlayer;

/* > 0; 0 is none. */
typedef int SceneId;

enum SceneKind
{
    SCENE_MODEL,
    SCENE_SPRITE,
    SCENE_FONT,
    SCENE_TEXTURE,
    SCENE_ANIMATION,
    SCENE_SOUND,
    SCENE_SONG,   /* a track of the cache */
    SCENE_JINGLE, /* the same, of its other table */
    SCENE_KINDS
};

/* An asset, as v3 has it: the member of its kind. */
union SceneData
{
    struct ToriDraw_ModelHandle model; /* one of the cache's own is lit as scenery */
    struct
    {
        struct ToriDraw_ModelHandle model; /* the same one */
        int height;                        /* above where it stands */
        int reach;                         /* from its middle, along x or z */
    } body;
    struct
    {
        struct ToriDraw_Sprite** frames;
        int count;
    } sprite;
    struct ToriDraw_Font* font;
    struct
    {
        struct ToriDraw_Texture* pixels;
        int name; /* what a model's faces call it */
    } texture;
    struct ToriDraw_Animation* animation;
    struct ToriDraw_Sound* sound;
    /* Either sort of song: its notes, instruments and samples, and v3's synth for it. Nobody else
     * has them. */
    struct ToriRS_MusicPlayer* song;
};

enum SceneGroup
{
    SCENE_STILL, /* a zone: baked once, in parts */
    SCENE_MOVING /* players, npcs: sent with the picture */
};

struct ScenePart
{
    uint32_t bytes;
    uint32_t vertices; /* 0: there is nothing to bake */
};

struct SceneRenderer
{
    void* user;

    /* TOLD: always quick, also in the middle of a packet. A place is counted from the world's
     * corner. */

    /* begin, its things, end: in one go. A moving group is given more later. `corner`: the
     * south-west corner of a still group's zone (a thing at its edge may have its middle in the
     * next one); NULL: it moves. */
    void (*group_begin)(
        void* user,
        SceneId group,
        enum SceneGroup kind,
        struct ToriDraw_Position const* corner);
    void (*group_add)(
        void* user,
        SceneId group,
        SceneId id,
        struct ToriDraw_ModelHandle model,
        struct ToriDraw_Position const* place);
    /* After group_add of it, of a still group: its vertices, as this renderer sends them, made by
     * somebody else (RendererFeatures.vertex_maker). Good until the group is shown or dropped. */
    void (*baked)(
        void* user,
        SceneId id,
        void const* vertices);
    void (*group_end)(
        void* user,
        SceneId group);
    void (*group_show)(
        void* user,
        SceneId group); /* every part of it was sent */
    void (*group_drop)(
        void* user,
        SceneId group); /* and its things */
    /* A thing of a moving group. With another model than before, that one is freed after the
     * call. */
    void (*posed)(
        void* user,
        SceneId id,
        struct ToriDraw_ModelHandle model,
        struct ToriDraw_Position const* place);
    void (*added)(
        void* user,
        SceneId id,
        enum SceneKind kind,
        union SceneData const* data); /* no sound */
    void (*removed)(
        void* user,
        SceneId id);             /* an asset, or a thing of either sort of group */
    void (*cleared)(void* user); /* all that was ever told */

    /* ASKED FOR WORK: only in a slice, for an asset or a still group. One part at a time, to its
     * send: so one scratch buffer is enough. But one without vertices is sent at any time, and is
     * not baked and gets no buffer. */

    /* How it is cut, the same at every ask until all is lost. 0, or no function: it needs no
     * upload. */
    int (*parts)(
        void* user,
        SceneId id,
        struct ScenePart const** out_parts);
    void (*bake)(
        void* user,
        SceneId id,
        int part,
        uint32_t from,
        uint32_t count); /* vertices */
    /* False: not now. Asked again in the next frame. */
    bool (*buffer)(
        void* user,
        SceneId id,
        int part);
    bool (*send)(
        void* user,
        SceneId id,
        int part);
};

struct SceneHow
{
    SceneId sound;
    enum ToriRS_AudioBus bus;
    /* As in struct ToriRS_AudioCommand. */
    int volume;
    int pan;
    int rate;
    int loop_count;
    int fade_ms;
};

struct SceneMixer
{
    void* user;

    void (*samples)(
        void* user,
        SceneId id,
        struct ToriDraw_Sound const* data);
    /* A song is computed while it plays. What plays of it (ToriRS_MusicPlayer::synth) is the
     * mixer's until removed(); the notes and the samples nobody writes any more. */
    void (*song)(
        void* user,
        SceneId id,
        struct ToriRS_MusicPlayer* song);
    /* What plays it stops. When this has returned no thread touches it: one that mixes does so
     * under a lock, a block at a time, and this takes that lock. So it waits for one block at
     * most. */
    void (*removed)(
        void* user,
        SceneId id);
    void (*volume)(
        void* user,
        enum ToriRS_AudioBus bus,
        int volume); /* 0..TORIRS_AUDIO_VOLUME_MAX */
    /* `voice` is the caller's number for what plays: one sound may play twice. A song may not.
     * `fade_ms`: it comes up from nothing. Of a change: it goes there, and one that goes to volume
     * 0 is over then. */
    void (*play)(
        void* user,
        int voice,
        struct SceneHow const* how);
    void (*change)(
        void* user,
        int voice,
        struct SceneHow const* how);
    void (*stop)(
        void* user,
        int voice);
};

#endif
