#ifndef V4_SCENE_COMMANDS_H
#define V4_SCENE_COMMANDS_H

/*
 * WHAT SCENE HANDS TO THE PLATFORM. Plain data: Scene calls nobody, and does not know who draws or
 * who plays. The GPU is the platform's alone.
 *
 * SOMEBODY WAITS FOR IT: a request in the queue (scheduler/io_queue.h, IO_UPLOAD) with a struct
 * SceneUpload. An asset is to go onto the GPU, or a zone, whose vertices are made already. The Task
 * that asks waits like for a read, and the bytes are its own until it has the answer.
 *
 * NOBODY WAITS FOR IT: a command in one of two buffers, for the renderer and for the mixer. The
 * platform reads them to their end each time that it has its turn: in every pump before it does an
 * upload, and before every picture. So a command that was written before an upload was asked for is
 * done before it.
 *
 * WHO FREES WHAT. All that is named here is Scene's. After the command that removes it (or that
 * gives a thing another model) it is good until the reader has gone past that command. Only then
 * Scene frees it and uses its id again.
 *
 * HELD. A zone that leaves the picture as it was made is let go, not dropped: nothing of it is
 * drawn, but it may be wanted again, and the renderer may keep its buffers until it needs the room
 * (which, and for how long: 3rd/trspk/core/trspk_zone.h, GPU MEMORY). A zone is made anew when the
 * map has it again, with new things. If its number is the same (SceneUpload.content), the renderer
 * answers UPLOAD_OPEN that it has it: then no vertex is made for it, and nothing sent. (If the
 * background thread makes them, they came with the zone: its number is known only then.)
 *
 * A READER THAT STOPS. The platform reads on when it cannot draw (the window is gone, a renderer is
 * just started), and throws away what it reads. If it does not read at all, Scene waits until
 * SCENE_UNREAD_MOST commands are unread, or SCENE_WAITING_MOST models wait to be freed (those of a
 * map or two), and no longer. Then it empties the buffer, but for one SCENE_BEGIN, frees all that
 * waited, and writes nothing more until that one is read; then it tells everything again.
 */
#include "audio/torirs_audio.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;
struct ToriRS_MusicPlayer;

/* > 0; 0 is none. Assets, groups and the things in groups have theirs from one row. */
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
    SCENE_STILL, /* a zone: its vertices are made once */
    SCENE_MOVING /* players, npcs: made with each picture */
};

/* A thing of a group. Its place is counted from the world's corner. */
struct SceneThing
{
    SceneId id; /* 0: it has gone since */
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;
    /* Of an upload: made by the renderer's maker (RendererFeatures.vertex_maker), counted from the
     * zone's corner. NULL: that maker leaves this one to the renderer, with each picture. */
    void const* vertices;
};

/* ---- what is waited for ---- */

/* A sprite, a font or a texture; or a still group. It goes up in parts, each by a request of its
 * own: a sprite in its frames, a group as the renderer cuts it. */
struct SceneUpload
{
    SceneId id; /* 0: it was taken back. Then nothing else in here is read, and all is done */
    bool is_group;
    enum SceneKind kind;
    union SceneData data;
    struct ToriDraw_Position corner; /* the south-west corner of the group's zone. A thing at its
                                      * edge may have its middle in the next one */
    struct SceneThing* things;
    int thing_count;
    /* Of a group: the same number, the same models in the same places, and none has gone. 0: not
     * known. */
    uint64_t content;
    int vertex_maker; /* whose their vertices are. The renderer may be another one since, that wants
                       * others: then this is done with nothing. They are read with the parts, not
                       * before */

    /* ---- answered with the first request ---- */
    /* The SCENE_BEGIN after which it was done. If another one was written since, the renderer has
     * nothing of it: so what is asked for after that is done with nothing, and all of it is asked
     * for again. */
    uint32_t begin;
    /* A group: the renderer holds it still, and draws these things for its own. It is up. */
    bool held;
    /* Of a group: into how many parts it was cut (0: there is nothing to send), and of each how
     * large it is, and whether there is a buffer on the GPU for it. There is room for as many as it
     * has things. */
    int part_count;
    struct SceneUploadSize
    {
        int kb;
        bool has_buffer;
    }* parts;
};

/* They are asked for in this order, and done in the order in which they were asked for. */
enum SceneUploadStep
{
    UPLOAD_OPEN,        /* a group: its things are read, and it is cut. Buffers that are free are
                         * taken for its parts. Nothing is sent */
    UPLOAD_MAKE_BUFFER, /* for a part of a group that has none: the dear one on a phone */
    UPLOAD_SEND         /* a part */
};

/* One request: ToriRS_IOItem::data. */
struct SceneUploadPart
{
    struct SceneUpload* of;
    enum SceneUploadStep step;
    int part;
};

/* ---- to the renderer ---- */

enum SceneCommandKind
{
    SCENE_BEGIN,  /* all that was ever told is forgotten, and nothing of it is read again */
    SCENE_ADD,    /* a sprite that was made here: the renderer takes it up when it first draws it */
    SCENE_GROUP,  /* a moving one; or a still one, for a renderer that uploads nothing */
    SCENE_THING,  /* one more of a moving group */
    SCENE_SHOW,   /* a group: it is drawn from now on */
    SCENE_DROP,   /* a group and its things. Of one that never came: nothing */
    SCENE_LET_GO, /* the same of a still one that was not changed: it may be held */
    SCENE_POSE,   /* of a thing of a moving group: another model, another pose, another place */
    SCENE_REMOVE  /* a thing, or an asset. Of one that never came: nothing */
};

struct SceneCommand
{
    enum SceneCommandKind kind;
    SceneId id;
    union
    {
        struct
        {
            uint32_t number;              /* of all SCENE_BEGIN, from 1 */
            struct ToriDraw_Scene* drawn; /* textures, sprites and fonts are read there */
        } begin;
        struct
        {
            enum SceneKind kind;
            union SceneData data;
        } add;
        struct
        {
            enum SceneGroup kind;
            struct ToriDraw_Position corner; /* of a still one */
            struct SceneThing const* things;
            int thing_count;
        } group;
        struct
        {
            SceneId group; /* of SCENE_THING */
            struct ToriDraw_ModelHandle model;
            struct ToriDraw_Position place;
        } thing;
    } u;
};

/* ---- to the mixer ---- */

struct SceneHow
{
    SceneId sound;
    enum ToriRS_AudioBus bus;
    /* As in struct ToriRS_AudioCommand. */
    int volume;
    int pan;
    int rate;
    int loop_count;
    int fade_ms; /* of a play: it comes up from nothing. Of a change: it goes there, and one that
                  * goes to volume 0 is over then */
};

enum MixerCommandKind
{
    MIXER_SAMPLES,
    MIXER_SONG,   /* computed while it plays. What plays of it (ToriRS_MusicPlayer::synth) is the
                   * mixer's until MIXER_REMOVE; the notes and the samples nobody writes any more */
    MIXER_REMOVE, /* what plays it stops. Whoever has read past this has no thread left in it */
    MIXER_VOLUME,
    MIXER_PLAY,
    MIXER_CHANGE,
    MIXER_STOP
};

struct MixerCommand
{
    enum MixerCommandKind kind;
    SceneId id;
    int voice; /* the caller's number for what plays: one sound may play twice. A song may not */
    union
    {
        struct ToriDraw_Sound const* samples;
        struct ToriRS_MusicPlayer* song;
        struct
        {
            enum ToriRS_AudioBus bus;
            int level; /* 0..TORIRS_AUDIO_VOLUME_MAX */
        } volume;
        struct SceneHow how;
    } u;
};

/* ---- the buffers ---- */

enum
{
    SCENE_UNREAD_MOST = 32768,
    SCENE_WAITING_MOST = 65536
};

/* Both are such a one. The platform makes them before the game and frees them after it. */
struct CommandBuffer
{
    void* commands;
    int command_bytes;
    int count; /* written and not thrown away yet */
    int capacity;
    int read;        /* of those */
    uint64_t passed; /* read before those */
};

struct SceneCommands
{
    struct CommandBuffer buffer;
};
struct MixerCommands
{
    struct CommandBuffer buffer;
};

struct SceneCommands*
SceneCommands_New(void);
void
SceneCommands_Free(struct SceneCommands* c); /* NULL is fine */
/* The next one, which is good until the next call. NULL: there is none. */
struct SceneCommand const*
SceneCommands_Next(struct SceneCommands* c);

struct MixerCommands*
MixerCommands_New(void);
void
MixerCommands_Free(struct MixerCommands* c); /* NULL is fine */
struct MixerCommand const*
MixerCommands_Next(struct MixerCommands* c);

/* ---- for the writer ---- */

/* Returns its number: the first one ever is 1. */
uint64_t
CommandBuffer_Put(
    struct CommandBuffer* b,
    void const* command);
/* The number of the last one that was read. */
uint64_t
CommandBuffer_Passed(struct CommandBuffer const* b);
int
CommandBuffer_Unread(struct CommandBuffer const* b);
/* Those that are unread count as read. */
void
CommandBuffer_Empty(struct CommandBuffer* b);

#endif
