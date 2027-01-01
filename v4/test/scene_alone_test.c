/*
 * Scene by itself: no GameCore, no scheduler, no cache, no renderer. This test does what Scene asks
 * for, with assets of its own, and it is linked with scene/ and what that needs alone
 * (`make -C v4 test-scene_alone`). scene_test.c has it with the real loaders.
 */
#include "audio/torirs_music.h"
#include "datatypes/music_song.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "scene/recipe.h"
#include "scene/scene.h"
#include "scheduler/io_queue.h"
#include "test/test_models.h"
#include "toridraw.h"
#include "toridraw_brightness.h"
#include "worker/vertex_maker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

enum
{
    TEXTURE_ID = 7 /* that the models here have */
};

static struct SceneCommands* g_to_renderer;
static struct MixerCommands* g_to_mixer;
static struct IoQueue* g_io;

static struct Scene*
open_scene(bool uploads)
{
    g_to_renderer = SceneCommands_New();
    g_to_mixer = MixerCommands_New();
    return Scene_New(
        g_to_renderer,
        (struct SceneRendererNeeds){ .uploads = uploads, .vertex_maker = uploads },
        g_to_mixer,
        2048,
        0);
}

static uint32_t g_begin; /* the last SCENE_RESET that the renderer has read */

static void
read_commands(void)
{
    struct SceneCommand const* command;

    while( (command = SceneCommands_TakeNext(g_to_renderer)) )
        if( command->kind == SCENE_RESET )
            g_begin = command->u.reset.number;
    while( MixerCommands_TakeNext(g_to_mixer) )
        ;
}

/* ---- Tasks are stepped here, without a scheduler ---- */

/* True: the Task has ended, and is freed. */
static bool
step_task(struct ToriRS_Task* task)
{
    struct ToriRS_Pass pass = { .door = g_io->requests };

    if( task->vtable->step(task, &pass) != TORIRS_STEP_DONE )
        return false;
    task->completed = 1;
    task->vtable->free(task);
    return true;
}

/* Answers all upload requests as a renderer does that sends a zone in one buffer. Returns how many
 * there were. */
static int
complete_uploads(void)
{
    struct ToriRS_IODoor* const door = g_io->requests;
    int const count = door->active_count;

    read_commands();
    for( int i = 0; i < count; i++ )
    {
        struct SceneUploadRequest const* const part = door->active[i]->data;

        CHECK((int)door->active[i]->kind == IO_UPLOAD);
        part->upload->reset_number = g_begin;
        if( part->upload->id && part->step == UPLOAD_PREPARE_CHUNKS )
            part->upload->chunk_count = 1;
        if( part->upload->id && part->step == UPLOAD_MAKE_BUFFER )
            part->upload->chunks[part->chunk].has_buffer = true;
        door->active[i]->pending = IO_DONE;
        door->active[i]->data = NULL; /* the Task's */
    }
    ToriRS_IO_Sent(door);
    return count;
}

static void
free_released_assets(struct Scene* s)
{
    struct ToriRS_Task* task;

    read_commands();
    while( (task = Scene_NextMaintenanceTask(s)) )
        CHECK(step_task(task));
}

/* ---- what is given ---- */

static union SceneData
create_model_data(int size)
{
    return (union SceneData){ .model =
                                  ToriDraw_ModelHandleOwned(create_test_model(size, TEXTURE_ID)) };
}

static union SceneData
create_sprite_data(void)
{
    union SceneData data = { .sprite = { .count = 1 } };
    uint32_t* const pixels = TORIDRAW_CALLOC(4, sizeof(*pixels));

    data.sprite.frames = TORIDRAW_MALLOC(sizeof(*data.sprite.frames));
    CHECK(pixels);
    CHECK(data.sprite.frames);
    data.sprite.frames[0] = ToriDraw_SpriteNewFromArgbOwned(pixels, 2, 2);
    return data;
}

static union SceneData
create_texture_data(void)
{
    static int texels[128 * 128];
    struct ToriDraw_Texture* const texture = TORIDRAW_CALLOC(1, sizeof(*texture));

    CHECK(texture);
    *texture = (struct ToriDraw_Texture){
        .texels = texels, .borrowed_texels = true, .width = 128, .height = 128, .opaque = true
    };
    return (union SceneData){
        .texture = { .pixels = texture, .name = TEXTURE_ID }
    };
}

static struct RSCache_MusicSong g_notes = { .midi_size = 1000 };

static union SceneData
create_song_data(void)
{
    struct ToriRS_MusicPlayer* const song = ToriMem_Calloc(ToriMem_Audio(), 1, sizeof(*song));

    CHECK(song);
    song->song = &g_notes;
    return (union SceneData){ .song = song };
}

static struct SceneRequest
expect_request(
    struct Scene* s,
    SceneId id)
{
    struct SceneRequest asked;

    CHECK(Scene_NextRequest(s, &asked));
    CHECK(asked.id == id);
    return asked;
}

static void
expect_no_request(struct Scene* s)
{
    struct SceneRequest asked;

    CHECK(!Scene_NextRequest(s, &asked));
}

static void
fill_asset(
    struct Scene* s,
    SceneId id,
    union SceneData data)
{
    CHECK(Scene_SetAssetData(s, id, &data));
    Scene_EndRequest(s, id);
}

/* ---- */

static void
test_two_askers(void)
{
    struct Scene* const s = open_scene(false);
    SceneId const id = Scene_LockAsset(s, SCENE_SPRITE, 5);
    struct SceneRequest asked;

    CHECK(Scene_LockAsset(s, SCENE_SPRITE, 5) == id);
    CHECK(Scene_LockAsset(s, SCENE_MODEL, 5) != id);
    asked = expect_request(s, id);
    CHECK(asked.kind == SCENE_SPRITE);
    CHECK(asked.cache_id == 5);
    CHECK(!asked.recipe);
    CHECK(Scene_LockAsset(s, SCENE_SPRITE, 5) == id);
    CHECK(expect_request(s, id + 1).kind == SCENE_MODEL);
    expect_no_request(s);
    CHECK(!Scene_GetAsset(s, id));
    fill_asset(s, id, create_sprite_data());
    CHECK(Scene_GetAsset(s, id)->sprite.count == 1);
    CHECK(Scene_TakeReadyModelOrSprite(s) == id);
    /* The cache has no such model: nobody is asked again. */
    CHECK(!Scene_IsMissing(s, id + 1));
    Scene_EndRequest(s, id + 1);
    CHECK(Scene_IsMissing(s, id + 1));
    Scene_UnlockAsset(s, id + 1);
    CHECK(Scene_LockAsset(s, SCENE_MODEL, 5) == id + 1);
    expect_no_request(s);
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("two who want the same have one id, and it is asked for once");
}

static void
test_let_go_meanwhile(void)
{
    struct Scene* const s = open_scene(false);
    SceneId id = Scene_LockAsset(s, SCENE_SPRITE, 5);

    Scene_UnlockAsset(s, id);
    expect_no_request(s); /* before it was asked for: never */
    id = Scene_LockAsset(s, SCENE_SPRITE, 5);
    (void)expect_request(s, id);
    Scene_UnlockAsset(s, id);
    fill_asset(s, id, create_sprite_data()); /* this scene keeps nothing: it has gone */
    CHECK(Scene_LockAsset(s, SCENE_SPRITE, 6) == id);
    (void)expect_request(s, id);
    Scene_UnlockAsset(s, id);
    CHECK(Scene_LockAsset(s, SCENE_SPRITE, 6) == id); /* wanted again in time */
    fill_asset(s, id, create_sprite_data());
    CHECK(Scene_GetAsset(s, id));
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("what is let go of while it is loaded goes when it has come");
}

/* Textures at once, for all others wait for them; what is of use at one moment beside a bank full
 * of icons; of each row the one that was wanted first. */
static void
test_order(void)
{
    struct Scene* const s = open_scene(false);
    SceneId sprites[SCENE_LOADS_AT_ONCE + 2];
    SceneId sequence;
    SceneId texture;

    for( int i = 0; i < SCENE_LOADS_AT_ONCE + 2; i++ )
        sprites[i] = Scene_LockAsset(s, SCENE_SPRITE, 100 + i);
    (void)expect_request(s, sprites[0]);
    sequence = Scene_LockAsset(s, SCENE_ANIMATION, 1);
    texture = Scene_LockAsset(s, SCENE_TEXTURE, TEXTURE_ID);
    (void)expect_request(s, texture);
    (void)expect_request(s, sequence);
    for( int i = 1; i < SCENE_LOADS_AT_ONCE; i++ )
        (void)expect_request(s, sprites[i]);
    expect_no_request(s);
    sequence = Scene_LockAsset(s, SCENE_ANIMATION, 2);
    (void)expect_request(s, sequence);
    expect_no_request(s);
    fill_asset(s, sprites[3], create_sprite_data());
    (void)expect_request(s, sprites[SCENE_LOADS_AT_ONCE]);
    expect_no_request(s);
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("%d are asked for at once, in the order in which they were wanted", SCENE_LOADS_AT_ONCE);
}

static void
test_body(void)
{
    struct Scene* const s = open_scene(false);
    struct SceneRecipe goblin = {
        .count = 3, .words = { 1, 2, 3 }
    };
    struct SceneRecipe const icon = {
        .is_icon = true, .count = 3, .words = { 1, 2, 4 }
    };
    SceneId const id = Scene_LockRecipe(s, &goblin);
    SceneId const other = Scene_LockRecipe(s, &icon);
    struct SceneRequest asked;
    SceneId texture;

    CHECK(Scene_LockRecipe(s, &goblin) == id);
    memset(goblin.words, 0, sizeof(goblin.words)); /* Scene has its own */
    asked = expect_request(s, id);
    CHECK(asked.kind == SCENE_MODEL);
    CHECK(asked.recipe);
    CHECK(asked.recipe->count == 3);
    CHECK(asked.recipe->words[2] == 3);
    asked = expect_request(s, other);
    CHECK(asked.kind == SCENE_SPRITE);
    CHECK(asked.recipe->is_icon);
    CHECK(!Scene_PendingTexturesTrigger(s));
    fill_asset(s, id, create_model_data(200));
    CHECK(Scene_GetAsset(s, id)->posable_model.height == 200);
    CHECK(Scene_GetAsset(s, id)->posable_model.reach == 200);
    CHECK(Scene_TakeReadyModel(s) == id);
    CHECK(!Scene_TakeReadyModel(s));
    /* Its texture is wanted with it, and by nobody else. */
    CHECK(Scene_PendingTexturesTrigger(s));
    CHECK(Scene_NextRequest(s, &asked));
    CHECK(asked.kind == SCENE_TEXTURE);
    CHECK(asked.cache_id == TEXTURE_ID);
    texture = asked.id;
    fill_asset(s, texture, create_texture_data());
    CHECK(!Scene_PendingTexturesTrigger(s));
    CHECK(ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(Scene_GetToriDrawScene(s))->texture_map, TEXTURE_ID));
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("a body is named by its numbers, and its textures are asked for with it");
}

/* It goes back to him who gave it, when the mixer is past it. */
static void
test_song(void)
{
    struct Scene* const s = open_scene(false);
    SceneId const id = Scene_LockAsset(s, SCENE_SONG, 3);
    SceneId other;
    union SceneData const song = create_song_data();
    union SceneData const last = create_song_data();

    (void)expect_request(s, id);
    fill_asset(s, id, song);
    free_released_assets(s);
    CHECK(Scene_GetAsset(s, id)->song == song.song);
    Scene_UnlockAsset(s, id);
    CHECK(!Scene_TakeUnusedSong(s)); /* it may still play */
    free_released_assets(s);
    CHECK(Scene_TakeUnusedSong(s) == song.song);
    CHECK(!Scene_TakeUnusedSong(s));
    ToriMem_Free(ToriMem_Audio(), song.song);
    other = Scene_LockAsset(s, SCENE_JINGLE, 3);
    (void)expect_request(s, other);
    fill_asset(s, other, last);
    Scene_FreeAssets(s);
    CHECK(Scene_TakeUnusedSong(s) == last.song);
    ToriMem_Free(ToriMem_Audio(), last.song);
    Scene_Free(s);
    OK("a song that has gone goes back to whoever gave it");
}

static size_t
measure_test_vertices(struct ToriDraw_ModelHandle model)
{
    return 64;
}

static void
write_test_vertices(
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    void* out)
{
    memset(out, place->x, 64);
}

/* A renderer with a GPU: what is given is filled when its upload is answered. */
static void
test_uploads(void)
{
    static struct VertexMaker const makers[2] = {
        { 0 },
        { .face_bytes = 32,
         .measure_bytes = measure_test_vertices,
         .make_vertices = write_test_vertices }
    };
    struct Scene* s;
    SceneId id;
    union SceneData data = create_sprite_data();
    struct ToriRS_Task* upload;
    struct ToriDraw_Position const corner = { 0 };
    SceneId group;

    VertexMakers_SetTable(makers, 2);
    s = open_scene(true);
    id = Scene_LockAsset(s, SCENE_SPRITE, 9);
    (void)expect_request(s, id);
    CHECK(!Scene_SetAssetData(s, id, &data));
    upload = CreateTask_SceneUpload(s, id);
    while( !step_task(upload) )
    {
        CHECK(!Scene_GetAsset(s, id));
        CHECK(complete_uploads() > 0);
    }
    CHECK(Scene_GetAsset(s, id));
    Scene_EndRequest(s, id);
    /* The upload of a zone waits for the textures of its models. */
    group = Scene_BeginGroup(s, SCENE_GROUP_STATIC, &corner);
    data = create_model_data(100);
    (void)Scene_AddToGroup(s, group, data.model, &corner);
    Scene_EndGroup(s, group);
    upload = CreateTask_SceneUpload(s, group);
    CHECK(!step_task(upload));
    CHECK(complete_uploads() == 0);
    {
        struct SceneRequest texture;
        struct ToriRS_Task* first;

        CHECK(Scene_NextRequest(s, &texture));
        data = create_texture_data();
        CHECK(!Scene_SetAssetData(s, texture.id, &data));
        first = CreateTask_SceneUpload(s, texture.id);
        while( !step_task(first) )
            CHECK(complete_uploads() > 0);
        Scene_EndRequest(s, texture.id);
    }
    CHECK(!step_task(upload));
    CHECK(complete_uploads() == 1); /* UPLOAD_PREPARE_CHUNKS of the zone */
    /* The zone is dropped during its upload. */
    Scene_RemoveGroup(s, group);
    while( !step_task(upload) )
        (void)complete_uploads();
    free_released_assets(s);
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("with a GPU an asset is filled when its upload is done");
}

static SceneId
lock_icon(
    struct Scene* s,
    int number)
{
    struct SceneRecipe const icon = { .is_icon = true, .count = 1, .words = { number } };

    return Scene_LockRecipe(s, &icon);
}

/* How many commands of this kind have been written since they were last read. */
static int
count_commands(enum SceneCommandKind kind)
{
    struct SceneCommand const* command;
    int count = 0;

    while( (command = SceneCommands_TakeNext(g_to_renderer)) )
        count += command->kind == kind;
    return count;
}

/* The player's brightness: the textures' pixels at once; an icon that is shown is loaded once more,
 * and is there all the while; one that nobody shows goes. */
static void
test_brightness(void)
{
    static int texels[128 * 128];
    struct Scene* const s = Scene_New(
        g_to_renderer = SceneCommands_New(),
        (struct SceneRendererNeeds){ .uploads = true, .vertex_maker = 1 },
        g_to_mixer = MixerCommands_New(),
        2048,
        1 << 20);
    SceneId ids[3]; /* shown, unlocked, and one that is loading when it changes */
    struct ToriDraw_Texture* texture;
    union SceneData data = create_texture_data();
    struct ToriDraw_Sprite* first;
    struct SceneRequest asked;
    SceneId id;

    for( int i = 0; i < 128 * 128; i++ )
        texels[i] = (int)0xff808080;
    texture = data.texture.pixels;
    texture->texels = texels;
    id = Scene_LockAsset(s, SCENE_TEXTURE, TEXTURE_ID);
    (void)expect_request(s, id);
    CHECK(!Scene_SetAssetData(s, id, &data));
    Scene_EndRequest(s, id);
    for( int i = 0; i < 3; i++ )
    {
        struct ToriRS_Task* upload;

        ids[i] = lock_icon(s, i);
        (void)expect_request(s, ids[i]);
        data = create_sprite_data();
        CHECK(!Scene_SetAssetData(s, ids[i], &data));
        upload = CreateTask_SceneUpload(s, ids[i]);
        while( !step_task(upload) )
            CHECK(complete_uploads() > 0);
        if( i < 2 )
            Scene_EndRequest(s, ids[i]);
    }
    Scene_UnlockAsset(s, ids[1]);
    first = Scene_GetAsset(s, ids[0])->sprite.frames[0];
    (void)count_commands(SCENE_BRIGHTNESS);

    CHECK(!Scene_SetBrightness(s, TORIDRAW_BRIGHTNESS_DEFAULT));
    CHECK(count_commands(SCENE_BRIGHTNESS) == 0);
    expect_no_request(s);

    CHECK(Scene_SetBrightness(s, 100));
    CHECK(count_commands(SCENE_BRIGHTNESS) == 1);
    CHECK((texture->texels[0] & 0xff) > 0x80);
    CHECK(Scene_GetAsset(s, ids[0])->sprite.frames[0] == first);
    asked = expect_request(s, ids[0]);
    CHECK(asked.recipe->words[0] == 0);
    expect_no_request(s); /* the second has gone, the third is loading */
    data = create_sprite_data();
    CHECK(Scene_SetAssetData(s, ids[0], &data)); /* no upload: the renderer takes it as it draws */
    CHECK(count_commands(SCENE_ADD_SPRITE) == 1);
    Scene_EndRequest(s, ids[0]);
    CHECK(Scene_GetAsset(s, ids[0])->sprite.frames[0] == data.sprite.frames[0]);
    Scene_EndRequest(s, ids[2]);
    (void)expect_request(s, ids[2]);
    data = create_sprite_data();
    CHECK(Scene_SetAssetData(s, ids[2], &data));
    Scene_EndRequest(s, ids[2]);
    expect_no_request(s);
    free_released_assets(s);
    CHECK(lock_icon(s, 0) == ids[0]);
    id = lock_icon(s, 1);
    (void)expect_request(s, id);
    Scene_EndRequest(s, id);

    CHECK(Scene_SetBrightness(s, TORIDRAW_BRIGHTNESS_DEFAULT));
    CHECK(texture->texels == texels);
    Scene_FreeAssets(s);
    Scene_Free(s);
    OK("another brightness: the textures at once, and the icons again");
}

int
main(void)
{
    static void (*const tests[])(
        void) = { test_two_askers, test_let_go_meanwhile, test_order,     test_body,
                  test_song,       test_uploads,          test_brightness };
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    before = ToriMem_LiveTotal();
    for( size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++ )
    {
        g_io = IoQueue_New();
        tests[i]();
        SceneCommands_Free(g_to_renderer);
        MixerCommands_Free(g_to_mixer);
        IoQueue_Free(g_io);
        ToriDraw_NormalsPoolDrain();
        ToriMem_PagePoolRelease();
        if( ToriMem_LiveTotal() != before )
        {
            ToriMem_DumpTree(stdout);
            printf(
                "FAIL test %d: %ld bytes are left\n", (int)i, (long)(ToriMem_LiveTotal() - before));
            return 1;
        }
    }
    printf("scene_alone: PASS\n");
    return 0;
}
