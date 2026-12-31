/* The ids, the groups, and the commands for the renderer and the mixer. upload.c and gone.c have
 * the Tasks. */
#include "audio/torirs_music.h"
#include "datatypes/music_song.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "toridraw_font.h"
#include "toridraw_map.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- slots and lists ---- */

struct SceneSlot*
SceneSlot_Get(
    struct Scene const* s,
    SceneId id)
{
    assert(s);
    assert(id > 0);
    assert(id < s->slot_count);
    return &s->pages[id / SLOTS_A_PAGE][id % SLOTS_A_PAGE];
}

static struct SceneSlot*
slot_used(
    struct Scene const* s,
    SceneId id,
    enum SlotUse use)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);

    assert(slot->use == use);
    return slot;
}

static SceneId
slot_take(
    struct Scene* s,
    enum SlotUse use)
{
    SceneId id = s->free;

    if( id )
        s->free = SceneSlot_Get(s, id)->next;
    else
    {
        id = s->slot_count++;
        if( id / SLOTS_A_PAGE == s->page_count )
        {
            s->pages = ToriMem_Realloc(
                ToriMem_Scene(), s->pages, ((size_t)s->page_count + 1) * sizeof(*s->pages));
            assert(s->pages);
            s->pages[s->page_count] =
                ToriMem_Calloc(ToriMem_Scene(), SLOTS_A_PAGE, sizeof(**s->pages));
            assert(s->pages[s->page_count]);
            s->page_count++;
        }
    }
    *SceneSlot_Get(s, id) = (struct SceneSlot){ .use = use };
    return id;
}

static void
slot_free(
    struct Scene* s,
    SceneId id)
{
    *SceneSlot_Get(s, id) = (struct SceneSlot){ .use = SLOT_FREE, .next = s->free };
    s->free = id;
}

static void
list_add(
    struct Scene* s,
    struct SceneList* list,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);

    slot->next = 0;
    slot->prev = list->last;
    if( list->last )
        SceneSlot_Get(s, list->last)->next = id;
    else
        list->first = id;
    list->last = id;
}

static void
list_take(
    struct Scene* s,
    struct SceneList* list,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);

    if( slot->prev )
        SceneSlot_Get(s, slot->prev)->next = slot->next;
    else
        list->first = slot->next;
    if( slot->next )
        SceneSlot_Get(s, slot->next)->prev = slot->prev;
    else
        list->last = slot->prev;
}

/* ---- made and freed ---- */

static enum ToriDraw_ScratchBufferSize
scratch_for(int vertices)
{
    return vertices <= 2048   ? TORIDRAW_SCRATCH_BUFFER_LOW_2K
           : vertices <= 4096 ? TORIDRAW_SCRATCH_BUFFER_MED_4K
           : vertices <= 8192 ? TORIDRAW_SCRATCH_BUFFER_HIGH_8K
                              : TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K;
}

/* ---- commands ---- */

static bool
is_drawn(struct Scene const* s)
{
    return s->to_renderer && !s->asleep;
}

static void
write_begin(struct Scene* s)
{
    (void)CommandBuffer_Put(
        &s->to_renderer->buffer,
        &(struct SceneCommand){
            .kind = SCENE_BEGIN, .u.begin = { .number = ++s->begins, .drawn = s->drawn }
    });
}

/* What he reads next is that all is forgotten, so nothing that waits is named any more. */
void
Scene_FallAsleep(struct Scene* s)
{
    assert(is_drawn(s));
    CommandBuffer_Empty(&s->to_renderer->buffer);
    write_begin(s);
    s->asleep = true;
}

static void
write_command(
    struct Scene* s,
    struct SceneCommand const* command)
{
    if( !is_drawn(s) )
        return;
    (void)CommandBuffer_Put(&s->to_renderer->buffer, command);
    if( CommandBuffer_Unread(&s->to_renderer->buffer) > SCENE_UNREAD_MOST )
        Scene_FallAsleep(s);
}

static void
write_simple(
    struct Scene* s,
    enum SceneCommandKind kind,
    SceneId id)
{
    write_command(s, &(struct SceneCommand){ .kind = kind, .id = id });
}

/* SCENE_THING or SCENE_POSE. */
static void
write_thing(
    struct Scene* s,
    enum SceneCommandKind kind,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);

    write_command(
        s,
        &(struct SceneCommand){
            .kind = kind,
            .id = id,
            .u.thing = { .group = slot->u.thing.group,
                        .model = slot->u.thing.model,
                        .place = slot->u.thing.place }
    });
}

/* False: nobody plays. */
static bool
write_sound(
    struct Scene* s,
    struct MixerCommand const* command)
{
    if( !s->to_mixer )
        return false;
    /* The platform reads after each step of the game, whether its device plays or not. */
    assert(CommandBuffer_Unread(&s->to_mixer->buffer) < SCENE_UNREAD_MOST);
    (void)CommandBuffer_Put(&s->to_mixer->buffer, command);
    return true;
}

void
Scene_SetNeeds(
    struct Scene* s,
    struct SceneNeeds needs)
{
    assert(s);
    assert(!needs.uploads || s->to_renderer);
    assert(!needs.uploads || needs.vertex_maker > 0);
    s->needs = needs;
}

struct SceneCounts
Scene_GetCounts(struct Scene const* s)
{
    struct SceneCounts counts;

    assert(s);
    counts = s->counts;
    counts.waiting =
        s->gone_drawn.end - s->gone_drawn.first + s->gone_played.end - s->gone_played.first;
    return counts;
}

struct Scene*
Scene_New(
    struct SceneCommands* to_renderer,
    struct SceneNeeds needs,
    struct MixerCommands* to_mixer,
    int model_vertices,
    size_t keep_bytes)
{
    struct Scene* const s = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*s));

    assert(s);
    s->to_renderer = to_renderer;
    s->to_mixer = to_mixer;
    Scene_SetNeeds(s, needs);
    s->keep_bytes = keep_bytes;
    s->slot_count = 1;
    ToriDraw_Init();
    s->drawn = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        scratch_for(model_vertices));
    assert(s->drawn);
    /* Its events are for v3's renderers. Of sprites and fonts it writes them all the same:
     * let_v3_forget. */
    ToriDraw_SceneSetRendererResources(s->drawn, false);
    ToriRS_TriggerOwner_Init(&s->textures_owner, TORIRS_OWNER_EXTERNAL, "the scene's textures");
    ToriRS_Trigger_Init(&s->textures_here, "the textures are here");
    if( is_drawn(s) )
        write_begin(s);
    return s;
}

/* The renderer has Scene's own commands, so what v3's scene wrote down for it goes at once. */
static void
let_v3_forget(struct Scene* s)
{
    ToriDraw_SceneFrameEnd(s->drawn);
}

/* v3's scene never lets an animation go: there is no ToriDraw_SceneAnimationRemove. So its table is
 * written here, as that would (ToriDraw_SceneSpriteRemove). */
static void
forget_animation(
    struct ToriDraw_Scene* drawn,
    int cache_id,
    struct ToriDraw_Animation const* animation)
{
    struct /* MapEntry_Animation, toridraw_scene.c */
    {
        int id;
        struct ToriDraw_Animation* animation;
    }* const entry = ToriDraw_MapSearch(drawn->animation_hmap, &cache_id, TORIDRAW_MAP_FIND);

    assert(entry);
    assert(entry->id == cache_id);
    assert(entry->animation == animation);
    /* A place that is used again is taken to have one, if this stays. */
    entry->animation = NULL;
    ToriDraw_MapSearch(drawn->animation_hmap, &cache_id, TORIDRAW_MAP_REMOVE);
}

static void
queue_unused_song(
    struct Scene* s,
    struct ToriRS_MusicPlayer* song)
{
    struct SceneUnusedSongs* const gone = &s->unused_songs;

    if( gone->count == gone->cap )
    {
        gone->cap = gone->cap ? gone->cap * 2 : 8;
        gone->all =
            ToriMem_Realloc(ToriMem_Scene(), gone->all, (size_t)gone->cap * sizeof(*gone->all));
        assert(gone->all);
    }
    gone->all[gone->count++] = song;
}

struct ToriRS_MusicPlayer*
Scene_TakeUnusedSong(struct Scene* s)
{
    assert(s);
    return s->unused_songs.count > 0 ? s->unused_songs.all[--s->unused_songs.count] : NULL;
}

static void
free_data(
    struct Scene* s,
    SceneId id,
    struct SceneSlot* slot)
{
    union SceneData const* const data = &slot->u.asset.data;
    int const cache_id = slot->u.asset.cache_id;

    switch( slot->u.asset.kind )
    {
    case SCENE_MODEL:
        ToriDraw_ModelHandleFree(data->model);
        break;
    case SCENE_SPRITE:
        ToriDraw_SceneSpriteRemove(s->drawn, id);
        break;
    case SCENE_FONT:
        ToriDraw_SceneFontRemove(s->drawn, id);
        break;
    case SCENE_TEXTURE:
        /* Another one of the same name may have come since, and freed this one. */
        if( ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(s->drawn)->texture_map, cache_id) ==
            data->texture.pixels )
            ToriDraw_SceneSetTexture(s->drawn, cache_id, NULL);
        break;
    case SCENE_ANIMATION:
        forget_animation(s->drawn, cache_id, data->animation);
        ToriDraw_AnimationFree(data->animation);
        break;
    case SCENE_SOUND:
        ToriDraw_SoundFree(data->sound);
        break;
    case SCENE_SONG:
    case SCENE_JINGLE:
        queue_unused_song(s, data->song);
        break;
    case SCENE_KINDS:
        assert(0 && "not a kind");
    }
    let_v3_forget(s);
}

/* ---- textures that are on their way ---- */

static void
texture_comes(
    struct Scene* s,
    struct SceneSlot* slot)
{
    assert(!slot->u.asset.coming);
    slot->u.asset.coming = true;
    if( s->textures_coming++ == 0 )
        ToriRS_Trigger_Prime(&s->textures_here, &s->textures_owner);
}

/* It is up, or it will never be. */
static void
texture_came(
    struct Scene* s,
    struct SceneSlot* slot)
{
    if( !slot->u.asset.coming )
        return;
    slot->u.asset.coming = false;
    if( --s->textures_coming == 0 )
        ToriRS_Trigger_Fire(&s->textures_here);
}

bool
Scene_WaitsForTextures(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);
    bool const reads_them =
        slot->use == SLOT_GROUP
            ? slot->u.group.kind == SCENE_STILL && slot->u.group.ended
            : slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_MODEL && !slot->u.asset.recipe;

    return s->textures_coming > 0 && s->needs.uploads && reads_them && !slot->up;
}

/* ---- */

static SceneId*
row_of(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id)
{
    return &s->rows[((uint32_t)cache_id * SCENE_KINDS + (uint32_t)kind) % KEY_ROWS];
}

/* Nobody can have it any more, or ask for it. It is freed when it is not read any more. */
static void
asset_free(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);
    SceneId* at = row_of(s, slot->u.asset.kind, slot->u.asset.cache_id);

    if( slot->sender )
        SceneUpload_TakeBack(slot->sender);
    texture_came(s, slot);
    while( *at != id )
        at = &SceneSlot_Get(s, *at)->u.asset.next_of_row;
    *at = slot->u.asset.next_of_row;
    slot->use = SLOT_GONE;
    if( !slot->told )
        SceneSlot_Free(s, id, SLOT_ASSET);
    else if( SceneKind_IsSound(slot->u.asset.kind) )
    {
        (void)write_sound(s, &(struct MixerCommand){ .kind = MIXER_REMOVE, .id = id });
        Scene_LetSoundGo(s, id);
    }
    else
    {
        write_simple(s, SCENE_REMOVE, id);
        Scene_LetGo(s, (struct SceneGone){ .id = id, .was = SLOT_ASSET });
    }
}

static void
thing_free(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);

    if( slot->u.thing.shown )
        SceneShown_Free(s, slot->u.thing.shown);
    else
        ToriDraw_ModelHandleFree(slot->u.thing.model);
    slot_free(s, id);
}

void
SceneSlot_Free(
    struct Scene* s,
    SceneId id,
    enum SlotUse was)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_GONE);
    SceneId next;

    assert(was != SLOT_FREE);
    assert(was != SLOT_GONE);
    if( was == SLOT_THING )
    {
        thing_free(s, id);
        return;
    }
    for( SceneId at = was == SLOT_GROUP ? slot->u.group.things.first : 0; at; at = next )
    {
        next = SceneSlot_Get(s, at)->next;
        thing_free(s, at);
    }
    if( was == SLOT_ASSET && slot->u.asset.here )
        free_data(s, id, slot);
    if( was == SLOT_ASSET )
        ToriMem_Free(ToriMem_Scene(), slot->u.asset.recipe);
    slot_free(s, id);
}

void
Scene_FreeAssets(struct Scene* s)
{
    assert(s);
    /* Nobody reads any more. */
    s->to_renderer = NULL;
    s->to_mixer = NULL;
    Scene_FreeAllGone(s);
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_Get(s, id)->use == SLOT_THING )
            thing_free(s, id);
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_Get(s, id)->use == SLOT_ASSET )
            asset_free(s, id);
}

void
Scene_Free(struct Scene* s)
{
    if( !s )
        return;
    assert(s->unused_songs.count == 0);
    ToriMem_Free(ToriMem_Scene(), s->unused_songs.all);
    ToriMem_Free(ToriMem_Scene(), s->filled_models.ids);
    ToriMem_Free(ToriMem_Scene(), s->filled_models_and_sprites.ids);
    ToriRS_Trigger_Retire(&s->textures_here);
    ToriDraw_SceneFree(s->drawn);
    for( int i = 0; i < s->page_count; i++ )
        ToriMem_Free(ToriMem_Scene(), s->pages[i]);
    ToriMem_Free(ToriMem_Scene(), s->pages);
    ToriMem_Free(ToriMem_Scene(), s);
}

/* ---- lock and unlock ---- */

/* Where one waits that is wanted. */
static struct SceneList*
wanted_list(
    struct Scene* s,
    enum SceneKind kind)
{
    return kind == SCENE_TEXTURE                            ? &s->wanted_textures
           : kind == SCENE_ANIMATION || kind == SCENE_SOUND ? &s->wanted_now
                                                            : &s->wanted;
}

/* NULL: there is no bound. */
static int*
running(
    struct Scene* s,
    struct SceneList const* list)
{
    return list == &s->wanted_textures ? NULL
           : list == &s->wanted_now    ? &s->now_running
                                       : &s->loads_running;
}

static bool
same_recipe(
    struct SceneRecipe const* a,
    struct SceneRecipe const* b)
{
    return a == b || (a && b && a->count == b->count &&
                      memcmp(a->words, b->words, (size_t)a->count * sizeof(*a->words)) == 0);
}

static struct SceneRecipe*
recipe_copy(struct SceneRecipe const* from)
{
    size_t const bytes =
        offsetof(struct SceneRecipe, words) + (size_t)from->count * sizeof(*from->words);
    struct SceneRecipe* const copy = ToriMem_Alloc(ToriMem_Scene(), bytes);

    assert(copy);
    memcpy(copy, from, bytes);
    return copy;
}

static SceneId
lock(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id,
    struct SceneRecipe const* recipe)
{
    struct SceneSlot* slot;
    SceneId* row;
    SceneId id;

    row = row_of(s, kind, cache_id);
    for( id = *row; id; id = slot->u.asset.next_of_row )
    {
        slot = SceneSlot_Get(s, id);
        if( slot->u.asset.kind != kind || slot->u.asset.cache_id != cache_id ||
            !same_recipe(slot->u.asset.recipe, recipe) )
            continue;
        if( slot->u.asset.locks++ == 0 && slot->u.asset.load == LOAD_ENDED && slot->u.asset.here )
        {
            list_take(s, &s->unlocked, id);
            s->unlocked_bytes -= slot->u.asset.bytes;
        }
        return id;
    }
    id = slot_take(s, SLOT_ASSET);
    slot = SceneSlot_Get(s, id);
    slot->u.asset.kind = kind;
    slot->u.asset.cache_id = cache_id;
    slot->u.asset.locks = 1;
    slot->u.asset.load = LOAD_WANTED;
    slot->u.asset.next_of_row = *row;
    if( recipe )
        slot->u.asset.recipe = recipe_copy(recipe);
    if( kind == SCENE_TEXTURE )
        texture_comes(s, slot);
    *row = id;
    list_add(s, wanted_list(s, kind), id);
    return id;
}

SceneId
Scene_Lock(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id)
{
    assert(s);
    assert(kind < SCENE_KINDS);
    assert(cache_id >= 0);
    return lock(s, kind, cache_id, NULL);
}

SceneId
Scene_LockBody(
    struct Scene* s,
    struct SceneRecipe const* recipe)
{
    uint32_t number = 2166136261u;

    assert(s);
    assert(recipe);
    for( int i = 0; i < recipe->count; i++ )
        number = (number ^ (uint32_t)recipe->words[i]) * 16777619u;
    return lock(s, recipe->is_icon ? SCENE_SPRITE : SCENE_MODEL, (int)number, recipe);
}

/* Nobody has it locked. It may stay, and then the one unlocked the longest ago may have to go. */
static void
unlocked(
    struct Scene* s,
    SceneId id)
{
    list_add(s, &s->unlocked, id);
    s->unlocked_bytes += SceneSlot_Get(s, id)->u.asset.bytes;
    while( s->unlocked_bytes > s->keep_bytes )
    {
        SceneId const oldest = s->unlocked.first;

        list_take(s, &s->unlocked, oldest);
        s->unlocked_bytes -= SceneSlot_Get(s, oldest)->u.asset.bytes;
        asset_free(s, oldest);
    }
}

void
Scene_Unlock(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);

    assert(slot->u.asset.locks > 0);
    /* Without data it stays: so the cache is not asked again. */
    if( --slot->u.asset.locks > 0 || slot->u.asset.load != LOAD_ENDED || !slot->u.asset.here )
        return;
    if( slot->u.asset.cache_id == -id &&
        (!slot->u.asset.recipe || slot->u.asset.recipe->count == 0) )
        asset_free(s, id);
    else
        unlocked(s, id);
}

union SceneData const*
Scene_Get(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = slot_used(s, id, SLOT_ASSET);

    return slot->up ? &slot->u.asset.data : NULL;
}

bool
Scene_IsMissing(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = slot_used(s, id, SLOT_ASSET);

    return slot->u.asset.load == LOAD_ENDED && !slot->u.asset.here;
}

int
Scene_GraphicId(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = slot_used(s, id, SLOT_ASSET);

    return slot->u.asset.kind == SCENE_SPRITE && !slot->u.asset.recipe &&
                   slot->u.asset.cache_id >= 0
               ? slot->u.asset.cache_id
               : -1;
}

struct ToriRS_Task*
Scene_NextMaintenanceTask(struct Scene* s)
{
    assert(s);
    if( !s->frees && Scene_CanFree(s) )
        return CreateTask_SceneFree(s);
    if( s->asleep && CommandBuffer_Unread(&s->to_renderer->buffer) == 0 )
        return CreateTask_SceneResend(s);
    return NULL;
}

bool
Scene_NextRequest(
    struct Scene* s,
    struct SceneRequest* out)
{
    assert(s);
    assert(out);
    for( ;; )
    {
        struct SceneList* const wanted =
            s->wanted_textures.first                                      ? &s->wanted_textures
            : s->wanted_now.first && s->now_running < SCENE_LOADS_AT_ONCE ? &s->wanted_now
                                                                          : &s->wanted;
        int* const runs = running(s, wanted);
        SceneId const id = wanted->first;
        struct SceneSlot* slot;

        if( !id || (runs && *runs == SCENE_LOADS_AT_ONCE) )
            return false;
        slot = SceneSlot_Get(s, id);

        list_take(s, wanted, id);
        if( slot->u.asset.locks == 0 )
        {
            asset_free(s, id);
            continue;
        }
        slot->u.asset.load = LOAD_RUNS;
        if( runs )
            ++*runs;
        *out = (struct SceneRequest){ .id = id,
                                      .kind = slot->u.asset.kind,
                                      .cache_id = slot->u.asset.cache_id,
                                      .recipe = slot->u.asset.recipe };
        return true;
    }
}

/* ---- filled ---- */

static void
push_filled(
    struct SceneFilled* filled,
    SceneId id)
{
    if( filled->count == filled->cap )
    {
        filled->cap = filled->cap ? filled->cap * 2 : 64;
        filled->ids = ToriMem_Realloc(
            ToriMem_Scene(), filled->ids, (size_t)filled->cap * sizeof(*filled->ids));
        assert(filled->ids);
    }
    filled->ids[filled->count++] = id;
}

/* Or it is a sprite that stays empty for good. */
static void
note_filled(
    struct Scene* s,
    SceneId id)
{
    enum SceneKind const kind = SceneSlot_Get(s, id)->u.asset.kind;

    if( kind == SCENE_MODEL )
        push_filled(&s->filled_models, id);
    if( kind == SCENE_MODEL || kind == SCENE_SPRITE )
        push_filled(&s->filled_models_and_sprites, id);
}

SceneId
Scene_NextFilledModel(struct Scene* s)
{
    struct SceneFilled* const filled = &s->filled_models;

    assert(s);
    while( filled->count > 0 )
    {
        SceneId const id = filled->ids[--filled->count];
        struct SceneSlot const* const slot = SceneSlot_Get(s, id);

        /* It may have gone since then, and its id be something else's. */
        if( slot->use == SLOT_ASSET && slot->up && slot->u.asset.kind == SCENE_MODEL )
            return id;
    }
    return 0;
}

SceneId
Scene_NextFilledModelOrSprite(struct Scene* s)
{
    struct SceneFilled* const filled = &s->filled_models_and_sprites;

    assert(s);
    while( filled->count > 0 )
    {
        SceneId const id = filled->ids[--filled->count];
        struct SceneSlot const* const slot = SceneSlot_Get(s, id);

        if( slot->use == SLOT_ASSET &&
            (slot->up || (slot->u.asset.kind == SCENE_SPRITE && Scene_IsMissing(s, id))) )
            return id;
    }
    return 0;
}

void
Scene_LockTexture(
    struct Scene* s,
    int name)
{
    if( name < 0 || name >= TORIDRAW_TEXTURE_ID_CAPACITY || s->names_texture[name] )
        return;
    s->names_texture[name] = true;
    Scene_Lock(s, SCENE_TEXTURE, name);
}

void
Scene_LockTextures(
    struct Scene* s,
    struct ToriDraw_Model const* model)
{
    for( int i = 0; model->face_textures && i < model->face_count; i++ )
        Scene_LockTexture(s, model->face_textures[i]);
}

struct ToriRS_Trigger*
Scene_PendingTexturesTrigger(struct Scene* s)
{
    assert(s);
    return s->textures_coming > 0 ? &s->textures_here : NULL;
}

/* Near enough for a budget. */
static size_t
bytes_of(
    enum SceneKind kind,
    union SceneData const* data)
{
    size_t bytes =
        kind == SCENE_MODEL ? ToriDraw_ModelHeapBytes(ToriDraw_ModelRead(data->model)) : 0;

    for( int i = 0; kind == SCENE_SPRITE && i < data->sprite.count; i++ )
        bytes += (size_t)data->sprite.frames[i]->width * (size_t)data->sprite.frames[i]->height * 4;
    for( int i = 0; kind == SCENE_FONT && i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        bytes += (size_t)data->font->glyph_width[i] * (size_t)data->font->glyph_height[i];
    if( kind == SCENE_ANIMATION )
    {
        struct ToriDraw_Animation const* const animation = data->animation;

        for( int i = 0; animation->frames && i < animation->frame_count; i++ )
            bytes += sizeof(*animation->frames) +
                     (size_t)animation->frames[i].length * 4 * sizeof(int16_t);
        if( animation->skeletal )
            bytes += ToriDraw_SkeletalTrackBytes(&animation->skeletal->palette) +
                     ToriDraw_SkeletalTrackBytes(&animation->skeletal->locals);
    }
    if( kind == SCENE_SOUND )
        bytes = (size_t)data->sound->sample_count * sizeof(int16_t);
    if( kind == SCENE_SONG || kind == SCENE_JINGLE )
        bytes = sizeof(*data->song) + (size_t)data->song->song->midi_size +
                (size_t)data->song->bank.sample_bytes;
    return bytes; /* a texture's pixels are the provider's, for good */
}

/* Of a model: how it covers what is behind it. */
static void
measure(union SceneData* data)
{
    struct ToriDraw_Model const* const model = ToriDraw_ModelRead(data->model);

    data->body.height = 0;
    data->body.reach = 0;
    for( int i = 0; i < model->vertex_count; i++ )
    {
        int const x = abs(model->vertices_x[i]);
        int const z = abs(model->vertices_z[i]);

        data->body.height =
            -model->vertices_y[i] > data->body.height ? -model->vertices_y[i] : data->body.height;
        data->body.reach = x > data->body.reach ? x : data->body.reach;
        data->body.reach = z > data->body.reach ? z : data->body.reach;
    }
}

struct SceneThing*
Scene_ListThings(
    struct Scene const* s,
    SceneId group,
    int* count)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, group);
    bool const as_wanted = slot->u.group.vertex_maker == s->needs.vertex_maker;
    struct SceneThing* things;
    int most = 0;

    assert(slot->use == SLOT_GROUP);
    assert(count);
    for( SceneId at = slot->u.group.things.first; at; at = SceneSlot_Get(s, at)->next )
        most++;
    things = ToriMem_Calloc(ToriMem_Scene(), (size_t)most + 1, sizeof(*things));
    assert(things);
    *count = 0;
    for( SceneId at = slot->u.group.things.first; at; at = SceneSlot_Get(s, at)->next )
    {
        struct SceneSlot const* const thing = SceneSlot_Get(s, at);

        if( thing->u.thing.model.kind != TORIDRAWMK_NONE )
            things[(*count)++] =
                (struct SceneThing){ .id = at,
                                     .model = thing->u.thing.model,
                                     .place = thing->u.thing.place,
                                     .vertices = as_wanted ? thing->u.thing.vertices : NULL };
    }
    return things;
}

void
Scene_TellGroup(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_GROUP);

    if( is_drawn(s) )
    {
        struct SceneCommand command = {
            .kind = SCENE_GROUP,
            .id = id,
            .u.group = { .kind = slot->u.group.kind, .corner = slot->u.group.corner }
        };
        struct SceneThing* const things = Scene_ListThings(s, id, &command.u.group.thing_count);

        command.u.group.things = things;
        write_command(s, &command);
        Scene_LetGo(s, (struct SceneGone){ .block = things });
    }
    slot->told = true;
    Scene_ComeUp(s, id);
}

/* An asset, now that it is here. */
static void
tell_asset(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);
    enum SceneKind const kind = slot->u.asset.kind;

    if( kind == SCENE_SOUND )
        slot->told = write_sound(
            s,
            &(struct MixerCommand){
                .kind = MIXER_SAMPLES, .id = id, .u.samples = slot->u.asset.data.sound });
    else if( SceneKind_IsSound(kind) )
        slot->told = write_sound(
            s,
            &(struct MixerCommand){
                .kind = MIXER_SONG, .id = id, .u.song = slot->u.asset.data.song });
    else
        slot->told = s->needs.uploads && SceneKind_GoesUp(kind);
}

bool
Scene_FillAsset(
    struct Scene* s,
    SceneId id,
    union SceneData const* data)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);
    enum SceneKind const kind = slot->u.asset.kind;

    assert(data);
    assert(slot->u.asset.load == LOAD_RUNS);
    assert(!slot->u.asset.here);
    slot->u.asset.here = true;
    slot->u.asset.data = *data;
    if( kind == SCENE_MODEL )
        measure(&slot->u.asset.data);
    slot->u.asset.bytes = bytes_of(kind, data);
    if( kind == SCENE_SPRITE )
        ToriDraw_SceneSpriteAdd(s->drawn, id, data->sprite.frames, data->sprite.count);
    if( kind == SCENE_FONT )
        ToriDraw_SceneFontAdd(s->drawn, id, data->font);
    if( kind == SCENE_TEXTURE )
        ToriDraw_SceneSetTexture(s->drawn, data->texture.name, data->texture.pixels);
    if( kind == SCENE_MODEL )
        Scene_LockTextures(s, ToriDraw_ModelRead(data->model));
    let_v3_forget(s);
    tell_asset(s, id);
    if( (s->needs.uploads && SceneKind_GoesUp(kind)) || Scene_WaitsForTextures(s, id) )
        return false;
    Scene_ComeUp(s, id);
    return true;
}

void
Scene_EndRequest(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);
    int* const runs = running(s, wanted_list(s, slot->u.asset.kind));

    assert(slot->u.asset.load == LOAD_RUNS);
    slot->u.asset.load = LOAD_ENDED;
    if( runs )
        --*runs;
    if( !slot->u.asset.here )
    {
        texture_came(s, slot);
        if( slot->u.asset.kind == SCENE_SPRITE )
            note_filled(s, id);
    }
    if( slot->u.asset.locks == 0 && slot->u.asset.here )
        unlocked(s, id);
}

/* Its number is one that no asset of the cache has. */
static SceneId
lock_made(
    struct Scene* s,
    enum SceneKind kind,
    union SceneData const* data)
{
    /* What says that a model is a body. */
    static struct SceneRecipe const nothing = { 0 };
    SceneId const id = slot_take(s, SLOT_ASSET);
    struct SceneSlot* const slot = SceneSlot_Get(s, id);
    SceneId* const row = row_of(s, kind, -id);

    slot->u.asset.kind = kind;
    slot->u.asset.cache_id = -id;
    slot->u.asset.recipe = kind == SCENE_MODEL ? recipe_copy(&nothing) : NULL;
    slot->u.asset.locks = 1;
    slot->u.asset.load = LOAD_RUNS;
    slot->u.asset.next_of_row = *row;
    *row = id;
    /* A sprite that was made is seen in the picture for which it was made: the renderer takes it up
     * when it draws it. */
    if( !Scene_FillAsset(s, id, data) )
    {
        write_command(
            s,
            &(struct SceneCommand){
                .kind = SCENE_ADD, .id = id, .u.add = { .kind = kind, .data = *data }
        });
        Scene_ComeUp(s, id);
    }
    slot->u.asset.load = LOAD_ENDED;
    return id;
}

SceneId
Scene_LockMade(
    struct Scene* s,
    struct ToriDraw_Sprite* sprite)
{
    union SceneData data = { .sprite = { .count = 1 } };

    assert(s);
    assert(sprite);
    data.sprite.frames = TORIDRAW_MALLOC(sizeof(*data.sprite.frames)); /* v3's scene frees it */
    assert(data.sprite.frames);
    data.sprite.frames[0] = sprite;
    return lock_made(s, SCENE_SPRITE, &data);
}

SceneId
Scene_LockMadeBody(
    struct Scene* s,
    struct ToriDraw_Model* model)
{
    assert(s);
    assert(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return lock_made(
        s, SCENE_MODEL, &(union SceneData){ .model = ToriDraw_ModelHandleOwned(model) });
}

void
Scene_ComeUp(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);

    assert(!slot->up);
    slot->up = true;
    if( slot->use == SLOT_ASSET )
    {
        texture_came(s, slot);
        note_filled(s, id);
        return;
    }
    assert(slot->use == SLOT_GROUP);
    for( SceneId at = slot->u.group.things.first; at; at = SceneSlot_Get(s, at)->next )
        SceneSlot_Get(s, at)->u.thing.vertices = NULL;
    if( slot->u.group.shown )
        write_simple(s, SCENE_SHOW, id);
}

struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s)
{
    assert(s);
    s->asleep = false;
    if( is_drawn(s) )
        write_begin(s);
    for( SceneId id = 1; id < s->slot_count; id++ )
    {
        struct SceneSlot* const slot = SceneSlot_Get(s, id);

        if( slot->use == SLOT_GROUP )
        {
            slot->told = false;
            slot->up = false;
        }
        if( slot->use != SLOT_ASSET || !SceneKind_GoesUp(slot->u.asset.kind) )
            continue;
        slot->told = slot->u.asset.here && s->needs.uploads;
        if( slot->up && slot->told )
        {
            slot->up = false;
            if( slot->u.asset.kind == SCENE_TEXTURE )
                texture_comes(s, slot);
        }
        /* One that is on its way is filled by its Task. */
    }
    return CreateTask_SceneUploadAll(s);
}

/* ---- groups ---- */

SceneId
Scene_GroupBegin(
    struct Scene* s,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    SceneId id;

    assert(s);
    if( kind == SCENE_STILL )
        assert(corner);
    else
        assert(!corner);
    id = slot_take(s, SLOT_GROUP);
    SceneSlot_Get(s, id)->u.group.kind = kind;
    if( kind == SCENE_STILL )
        SceneSlot_Get(s, id)->u.group.corner = *corner;
    return id;
}

SceneId
Scene_GroupAdd(
    struct Scene* s,
    SceneId group,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);
    struct SceneSlot* thing;
    SceneId id;

    assert(place);
    assert(slot->u.group.kind == SCENE_MOVING || !slot->u.group.ended);
    Scene_LockTextures(s, ToriDraw_ModelRead(model));
    id = slot_take(s, SLOT_THING);
    thing = SceneSlot_Get(s, id);
    thing->u.thing.group = group;
    thing->u.thing.model = model;
    thing->u.thing.place = *place;
    list_add(s, &slot->u.group.things, id);
    if( slot->told )
        write_thing(s, SCENE_THING, id);
    return id;
}

void
Scene_SetVertices(
    struct Scene* s,
    SceneId id,
    int vertex_maker,
    void const* vertices)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);
    struct SceneSlot* const group = SceneSlot_Get(s, slot->u.thing.group);

    assert(vertices);
    assert(vertex_maker > 0);
    assert(!group->u.group.ended);
    assert(group->u.group.vertex_maker == 0 || group->u.group.vertex_maker == vertex_maker);
    group->u.group.vertex_maker = vertex_maker;
    slot->u.thing.vertices = vertices;
}

void
Scene_SetContent(
    struct Scene* s,
    SceneId group,
    uint64_t content)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    assert(slot->u.group.kind == SCENE_STILL);
    assert(!slot->u.group.ended);
    slot->u.group.content = content;
}

void
Scene_GroupEnd(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    assert(!slot->u.group.ended);
    slot->u.group.ended = true;
    /* Else it is told by its upload. */
    if( slot->u.group.kind == SCENE_MOVING || !s->needs.uploads )
        Scene_TellGroup(s, group);
}

void
Scene_GroupShow(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    assert(slot->u.group.ended);
    assert(!slot->u.group.shown);
    slot->u.group.shown = true;
    if( slot->up )
        write_simple(s, SCENE_SHOW, group);
}

static void
drop_group(
    struct Scene* s,
    SceneId group,
    enum SceneCommandKind how)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    if( slot->sender )
        SceneUpload_TakeBack(slot->sender);
    /* The renderer may have a part of it. */
    if( slot->told || slot->sender )
        write_simple(s, how, group);
    for( SceneId id = slot->u.group.things.first; id; id = SceneSlot_Get(s, id)->next )
        SceneSlot_Get(s, id)->use = SLOT_GONE;
    slot->use = SLOT_GONE;
    Scene_LetGo(s, (struct SceneGone){ .id = group, .was = SLOT_GROUP });
}

void
Scene_GroupDrop(
    struct Scene* s,
    SceneId group)
{
    drop_group(s, group, SCENE_DROP);
}

void
Scene_GroupLetGo(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot const* const slot = slot_used(s, group, SLOT_GROUP);

    drop_group(s, group, slot->up && slot->u.group.content ? SCENE_LET_GO : SCENE_DROP);
}

void
Scene_SetPosed(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);
    struct SceneSlot const* const group = SceneSlot_Get(s, slot->u.thing.group);
    struct ToriDraw_ModelHandle const before = slot->u.thing.model;

    assert(place);
    assert(group->u.group.kind == SCENE_MOVING);
    assert(!slot->u.thing.shown);
    slot->u.thing.model = model;
    slot->u.thing.place = *place;
    if( group->told )
        write_thing(s, SCENE_POSE, id);
    if( ToriDraw_ModelRead(before) == ToriDraw_ModelRead(model) )
        return;
    Scene_LockTextures(s, ToriDraw_ModelRead(model));
    Scene_LetGo(s, (struct SceneGone){ .model = before });
}

SceneId
SceneThing_New(
    struct Scene* s,
    SceneId group)
{
    SceneId const id = slot_take(s, SLOT_THING);
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    assert(slot->u.group.kind == SCENE_MOVING);
    SceneSlot_Get(s, id)->u.thing.group = group;
    list_add(s, &slot->u.group.things, id);
    return id;
}

struct ToriDraw_Model const*
SceneThing_Show(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_Model const* model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);
    bool const told = SceneSlot_Get(s, slot->u.thing.group)->told;
    bool const first = slot->u.thing.model.kind == TORIDRAWMK_NONE;
    bool const stays = !model && memcmp(place, &slot->u.thing.place, sizeof(*place)) == 0;

    /* A handle that says "written by its owner"; the renderer only reads. */
    if( model )
        slot->u.thing.model = ToriDraw_ModelHandleOwned((struct ToriDraw_Model*)model);
    slot->u.thing.place = *place;
    /* With no model yet there is nothing to be told of. */
    if( told && slot->u.thing.model.kind != TORIDRAWMK_NONE && (first || !stays) )
        write_thing(s, first ? SCENE_THING : SCENE_POSE, id);
    return ToriDraw_ModelRead(slot->u.thing.model);
}

void
Scene_Remove(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);
    struct SceneSlot* const group = SceneSlot_Get(s, slot->u.thing.group);

    group->u.group.content = 0;
    if( group->sender )
        SceneUpload_StrikeOut(group->sender, id);
    if( (group->told || group->sender) && slot->u.thing.model.kind != TORIDRAWMK_NONE )
        write_simple(s, SCENE_REMOVE, id);
    list_take(s, &group->u.group.things, id);
    slot->use = SLOT_GONE;
    Scene_LetGo(s, (struct SceneGone){ .id = id, .was = SLOT_THING });
}

/* ---- sound ---- */

void
Scene_SetVolume(
    struct Scene* s,
    enum ToriRS_AudioBus bus,
    int volume)
{
    assert(s);
    (void)write_sound(
        s,
        &(struct MixerCommand){
            .kind = MIXER_VOLUME, .u.volume = { .bus = bus, .level = volume }
    });
}

void
Scene_PlayVoice(
    struct Scene* s,
    int voice,
    struct SceneHow const* how)
{
    assert(s);
    assert(how);
    assert(Scene_Get(s, how->sound));
    (void)write_sound(
        s, &(struct MixerCommand){ .kind = MIXER_PLAY, .voice = voice, .u.how = *how });
}

void
Scene_ChangeVoice(
    struct Scene* s,
    int voice,
    struct SceneHow const* how)
{
    assert(s);
    assert(how);
    (void)write_sound(
        s, &(struct MixerCommand){ .kind = MIXER_CHANGE, .voice = voice, .u.how = *how });
}

void
Scene_StopVoice(
    struct Scene* s,
    int voice)
{
    assert(s);
    (void)write_sound(s, &(struct MixerCommand){ .kind = MIXER_STOP, .voice = voice });
}

struct ToriDraw_Scene*
Scene_ToriDraw(struct Scene* s)
{
    assert(s);
    return s->drawn;
}

bool
Scene_FindThing(
    struct Scene const* s,
    SceneId id,
    struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Position* place)
{
    struct SceneSlot const* slot;

    assert(s);
    assert(id > 0);
    assert(model);
    assert(place);
    slot = SceneSlot_Get(s, id);
    if( slot->use != SLOT_THING || slot->u.thing.model.kind == TORIDRAWMK_NONE )
        return false;
    *model = slot->u.thing.model;
    *place = slot->u.thing.place;
    return true;
}
