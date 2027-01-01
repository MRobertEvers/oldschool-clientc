/* The ids, the groups, and the commands for the renderer and the mixer. upload.c and
 * deferred_free.c have the Tasks. */
#include "audio/torirs_music.h"
#include "datatypes/music_song.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "toridraw_brightness.h"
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
SceneSlot_GetById(
    struct Scene const* s,
    SceneId id)
{
    assert(s);
    assert(id > 0);
    assert(id < s->slot_count);
    return &s->pages[id / SLOTS_PER_PAGE][id % SLOTS_PER_PAGE];
}

static struct SceneSlot*
get_slot_in_use(
    struct Scene const* s,
    SceneId id,
    enum SlotUse use)
{
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);

    assert(slot->use == use);
    return slot;
}

static SceneId
allocate_slot(
    struct Scene* s,
    enum SlotUse use)
{
    SceneId id = s->free_slot;

    if( id )
        s->free_slot = SceneSlot_GetById(s, id)->next;
    else
    {
        id = s->slot_count++;
        if( id / SLOTS_PER_PAGE == s->page_count )
        {
            s->pages = ToriMem_Realloc(
                ToriMem_Scene(), s->pages, ((size_t)s->page_count + 1) * sizeof(*s->pages));
            assert(s->pages);
            s->pages[s->page_count] =
                ToriMem_Calloc(ToriMem_Scene(), SLOTS_PER_PAGE, sizeof(**s->pages));
            assert(s->pages[s->page_count]);
            s->page_count++;
        }
    }
    *SceneSlot_GetById(s, id) = (struct SceneSlot){ .use = use };
    return id;
}

static void
release_slot(
    struct Scene* s,
    SceneId id)
{
    *SceneSlot_GetById(s, id) = (struct SceneSlot){ .use = SLOT_FREE, .next = s->free_slot };
    s->free_slot = id;
}

static void
list_add(
    struct Scene* s,
    struct SceneList* list,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);

    slot->next = 0;
    slot->prev = list->last;
    if( list->last )
        SceneSlot_GetById(s, list->last)->next = id;
    else
        list->first = id;
    list->last = id;
}

static void
list_remove(
    struct Scene* s,
    struct SceneList* list,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

    if( slot->prev )
        SceneSlot_GetById(s, slot->prev)->next = slot->next;
    else
        list->first = slot->next;
    if( slot->next )
        SceneSlot_GetById(s, slot->next)->prev = slot->prev;
    else
        list->last = slot->prev;
}

/* ---- made and freed ---- */

static enum ToriDraw_ScratchBufferSize
choose_scratch_size(int vertices)
{
    return vertices <= 2048   ? TORIDRAW_SCRATCH_BUFFER_LOW_2K
           : vertices <= 4096 ? TORIDRAW_SCRATCH_BUFFER_MED_4K
           : vertices <= 8192 ? TORIDRAW_SCRATCH_BUFFER_HIGH_8K
                              : TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K;
}

/* ---- commands ---- */

static bool
has_active_renderer(struct Scene const* s)
{
    return s->to_renderer && !s->commands_suspended;
}

static void
write_reset_command(struct Scene* s)
{
    (void)CommandBuffer_WriteCommand(
        &s->to_renderer->buffer,
        &(struct SceneCommand){
            .kind = SCENE_RESET,
            .u.reset = { .number = ++s->reset_count, .toridraw_scene = s->toridraw_scene }
    });
}

/* What he reads next is that all is forgotten, so nothing that waits is named any more. */
void
Scene_SuspendCommands(struct Scene* s)
{
    assert(has_active_renderer(s));
    CommandBuffer_DiscardAll(&s->to_renderer->buffer);
    write_reset_command(s);
    s->commands_suspended = true;
}

static void
write_command(
    struct Scene* s,
    struct SceneCommand const* command)
{
    if( !has_active_renderer(s) )
        return;
    (void)CommandBuffer_WriteCommand(&s->to_renderer->buffer, command);
    if( CommandBuffer_CountUnread(&s->to_renderer->buffer) > SCENE_MAX_UNREAD )
        Scene_SuspendCommands(s);
}

static void
write_id_command(
    struct Scene* s,
    enum SceneCommandKind kind,
    SceneId id)
{
    write_command(s, &(struct SceneCommand){ .kind = kind, .id = id });
}

/* SCENE_ADD_INSTANCE or SCENE_UPDATE_INSTANCE. */
static void
write_instance_command(
    struct Scene* s,
    enum SceneCommandKind kind,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

    write_command(
        s,
        &(struct SceneCommand){
            .kind = kind,
            .id = id,
            .u.instance = { .group = slot->u.instance.group,
                           .model = slot->u.instance.model,
                           .place = slot->u.instance.place }
    });
}

/* False: nobody plays. */
static bool
write_mixer_command(
    struct Scene* s,
    struct MixerCommand const* command)
{
    if( !s->to_mixer )
        return false;
    /* The platform reads after each step of the game, whether its device plays or not. */
    assert(CommandBuffer_CountUnread(&s->to_mixer->buffer) < SCENE_MAX_UNREAD);
    (void)CommandBuffer_WriteCommand(&s->to_mixer->buffer, command);
    return true;
}

void
Scene_SetRendererNeeds(
    struct Scene* s,
    struct SceneRendererNeeds needs)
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
    counts.deferred_frees =
        s->renderer_frees.end - s->renderer_frees.first + s->mixer_frees.end - s->mixer_frees.first;
    return counts;
}

struct Scene*
Scene_New(
    struct SceneCommands* to_renderer,
    struct SceneRendererNeeds needs,
    struct MixerCommands* to_mixer,
    int model_vertices,
    size_t keep_bytes)
{
    struct Scene* const s = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*s));

    assert(s);
    s->to_renderer = to_renderer;
    s->to_mixer = to_mixer;
    Scene_SetRendererNeeds(s, needs);
    s->cache_limit_bytes = keep_bytes;
    s->slot_count = 1;
    ToriDraw_Init();
    s->toridraw_scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        choose_scratch_size(model_vertices));
    assert(s->toridraw_scene);
    /* Its events are for v3's renderers. Of sprites and fonts it writes them all the same:
     * clear_v3_events. */
    ToriDraw_SceneSetRendererResources(s->toridraw_scene, false);
    ToriRS_TriggerOwner_Init(&s->textures_owner, TORIRS_OWNER_EXTERNAL, "the scene's textures");
    ToriRS_Trigger_Init(&s->textures_ready, "the textures are here");
    if( has_active_renderer(s) )
        write_reset_command(s);
    return s;
}

/* The renderer has Scene's own commands, so what v3's scene wrote down for it goes at once. */
static void
clear_v3_events(struct Scene* s)
{
    ToriDraw_SceneFrameEnd(s->toridraw_scene);
}

/* v3's scene never lets an animation go: there is no ToriDraw_SceneAnimationRemove. So its table is
 * written here, as that would (ToriDraw_SceneSpriteRemove). */
static void
remove_v3_animation(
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
free_asset_data(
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
        ToriDraw_SceneSpriteRemove(s->toridraw_scene, id);
        break;
    case SCENE_FONT:
        ToriDraw_SceneFontRemove(s->toridraw_scene, id);
        break;
    case SCENE_TEXTURE:
        /* Another one of the same name may have come since, and freed this one. */
        if( ToriDraw_TextureMapGet(
                &ToriDraw_SceneTexState(s->toridraw_scene)->texture_map, cache_id) ==
            data->texture.pixels )
            ToriDraw_SceneSetTexture(s->toridraw_scene, cache_id, NULL);
        break;
    case SCENE_ANIMATION:
        remove_v3_animation(s->toridraw_scene, cache_id, data->animation);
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
    clear_v3_events(s);
}

/* ---- textures that are on their way ---- */

static void
add_pending_texture(
    struct Scene* s,
    struct SceneSlot* slot)
{
    assert(!slot->u.asset.texture_pending);
    slot->u.asset.texture_pending = true;
    if( s->textures_pending++ == 0 )
        ToriRS_Trigger_Prime(&s->textures_ready, &s->textures_owner);
}

/* It is up, or it will never be. */
static void
remove_pending_texture(
    struct Scene* s,
    struct SceneSlot* slot)
{
    if( !slot->u.asset.texture_pending )
        return;
    slot->u.asset.texture_pending = false;
    if( --s->textures_pending == 0 )
        ToriRS_Trigger_Fire(&s->textures_ready);
}

bool
Scene_MustWaitForTextures(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, id);
    bool const reads_them =
        slot->use == SLOT_GROUP
            ? slot->u.group.kind == SCENE_GROUP_STATIC && slot->u.group.is_complete
            : slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_MODEL && !slot->u.asset.recipe;

    return s->textures_pending > 0 && s->needs.uploads && reads_them && !slot->is_ready;
}

/* ---- */

static SceneId*
find_asset_row(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id)
{
    return &s->asset_rows[((uint32_t)cache_id * SCENE_KINDS + (uint32_t)kind) % ASSET_HASH_ROWS];
}

/* Nobody can have it any more, or ask for it. It is freed when it is not read any more. */
static void
remove_asset(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_ASSET);
    SceneId* at = find_asset_row(s, slot->u.asset.kind, slot->u.asset.cache_id);

    if( slot->upload_task )
        SceneUpload_CancelTask(slot->upload_task);
    remove_pending_texture(s, slot);
    while( *at != id )
        at = &SceneSlot_GetById(s, *at)->u.asset.next_in_row;
    *at = slot->u.asset.next_in_row;
    slot->use = SLOT_FREE_PENDING;
    if( !slot->is_sent )
        SceneSlot_FreeContents(s, id, SLOT_ASSET);
    else if( SceneKind_IsSound(slot->u.asset.kind) )
    {
        (void)write_mixer_command(s, &(struct MixerCommand){ .kind = MIXER_REMOVE, .id = id });
        Scene_FreeSoundWhenPlayed(s, id);
    }
    else
    {
        write_id_command(s, SCENE_REMOVE, id);
        Scene_FreeWhenDrawn(s, (struct SceneDeferredFree){ .id = id, .slot_use = SLOT_ASSET });
    }
}

static void
free_instance(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

    if( slot->u.instance.is_shown )
        ModelInstancePose_Free(s, slot->u.instance.is_shown);
    else
        ToriDraw_ModelHandleFree(slot->u.instance.model);
    release_slot(s, id);
}

void
SceneSlot_FreeContents(
    struct Scene* s,
    SceneId id,
    enum SlotUse was)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_FREE_PENDING);
    SceneId next;

    assert(was != SLOT_FREE);
    assert(was != SLOT_FREE_PENDING);
    if( was == SLOT_INSTANCE )
    {
        free_instance(s, id);
        return;
    }
    for( SceneId at = was == SLOT_GROUP ? slot->u.group.instances.first : 0; at; at = next )
    {
        next = SceneSlot_GetById(s, at)->next;
        free_instance(s, at);
    }
    if( was == SLOT_ASSET && slot->u.asset.is_loaded )
        free_asset_data(s, id, slot);
    if( was == SLOT_ASSET )
        ToriMem_Free(ToriMem_Scene(), slot->u.asset.recipe);
    release_slot(s, id);
}

void
Scene_FreeAssets(struct Scene* s)
{
    assert(s);
    /* Nobody reads any more. */
    s->to_renderer = NULL;
    s->to_mixer = NULL;
    Scene_FreeAllDeferred(s);
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_GetById(s, id)->use == SLOT_INSTANCE )
            free_instance(s, id);
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_GetById(s, id)->use == SLOT_ASSET )
            remove_asset(s, id);
}

void
Scene_Free(struct Scene* s)
{
    if( !s )
        return;
    assert(s->unused_songs.count == 0);
    ToriMem_Free(ToriMem_Scene(), s->unused_songs.all);
    ToriMem_Free(ToriMem_Scene(), s->ready_models.ids);
    ToriMem_Free(ToriMem_Scene(), s->ready_models_and_sprites.ids);
    ToriRS_Trigger_Retire(&s->textures_ready);
    ToriDraw_SceneFree(s->toridraw_scene);
    ToriDraw_EndBrightness();
    for( int i = 0; i < s->page_count; i++ )
        ToriMem_Free(ToriMem_Scene(), s->pages[i]);
    ToriMem_Free(ToriMem_Scene(), s->pages);
    ToriMem_Free(ToriMem_Scene(), s);
}

/* ---- lock and unlock ---- */

/* Where one waits that is wanted. */
static struct SceneList*
find_queue(
    struct Scene* s,
    enum SceneKind kind)
{
    return kind == SCENE_TEXTURE                            ? &s->queued_textures
           : kind == SCENE_ANIMATION || kind == SCENE_SOUND ? &s->queued_urgent
                                                            : &s->queued;
}

/* NULL: there is no bound. */
static int*
get_running_count(
    struct Scene* s,
    struct SceneList const* list)
{
    return list == &s->queued_textures ? NULL
           : list == &s->queued_urgent ? &s->urgent_running
                                       : &s->loads_running;
}

static bool
is_same_recipe(
    struct SceneRecipe const* a,
    struct SceneRecipe const* b)
{
    return a == b || (a && b && a->count == b->count &&
                      memcmp(a->words, b->words, (size_t)a->count * sizeof(*a->words)) == 0);
}

static struct SceneRecipe*
copy_recipe(struct SceneRecipe const* from)
{
    size_t const bytes =
        offsetof(struct SceneRecipe, words) + (size_t)from->count * sizeof(*from->words);
    struct SceneRecipe* const copy = ToriMem_Alloc(ToriMem_Scene(), bytes);

    assert(copy);
    memcpy(copy, from, bytes);
    return copy;
}

static void
remove_from_cache(
    struct Scene* s,
    SceneId id)
{
    list_remove(s, &s->cached, id);
    s->cached_bytes -= SceneSlot_GetById(s, id)->u.asset.bytes;
}

static bool
is_icon(struct SceneSlot const* slot)
{
    return slot->u.asset.kind == SCENE_SPRITE && slot->u.asset.recipe;
}

/* An icon that is there: it is loaded once more, and stays what it is until then. */
static void
queue_again(
    struct Scene* s,
    SceneId id)
{
    SceneSlot_GetById(s, id)->u.asset.load = LOAD_QUEUED;
    list_add(s, &s->queued, id);
}

static SceneId
lock_asset(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id,
    struct SceneRecipe const* recipe)
{
    struct SceneSlot* slot;
    SceneId* row;
    SceneId id;

    row = find_asset_row(s, kind, cache_id);
    for( id = *row; id; id = slot->u.asset.next_in_row )
    {
        slot = SceneSlot_GetById(s, id);
        if( slot->u.asset.kind != kind || slot->u.asset.cache_id != cache_id ||
            !is_same_recipe(slot->u.asset.recipe, recipe) )
            continue;
        if( slot->u.asset.locks++ == 0 && slot->u.asset.load == LOAD_ENDED &&
            slot->u.asset.is_loaded )
        {
            remove_from_cache(s, id);
        }
        return id;
    }
    id = allocate_slot(s, SLOT_ASSET);
    slot = SceneSlot_GetById(s, id);
    slot->u.asset.kind = kind;
    slot->u.asset.cache_id = cache_id;
    slot->u.asset.locks = 1;
    slot->u.asset.load = LOAD_QUEUED;
    slot->u.asset.next_in_row = *row;
    if( recipe )
        slot->u.asset.recipe = copy_recipe(recipe);
    if( kind == SCENE_TEXTURE )
        add_pending_texture(s, slot);
    *row = id;
    list_add(s, find_queue(s, kind), id);
    return id;
}

SceneId
Scene_LockAsset(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id)
{
    assert(s);
    assert(kind < SCENE_KINDS);
    assert(cache_id >= 0);
    return lock_asset(s, kind, cache_id, NULL);
}

SceneId
Scene_LockRecipe(
    struct Scene* s,
    struct SceneRecipe const* recipe)
{
    uint32_t number = 2166136261u;

    assert(s);
    assert(recipe);
    for( int i = 0; i < recipe->count; i++ )
        number = (number ^ (uint32_t)recipe->words[i]) * 16777619u;
    return lock_asset(s, recipe->is_icon ? SCENE_SPRITE : SCENE_MODEL, (int)number, recipe);
}

/* Nobody has it locked. It may stay, and then the one unlocked the longest ago may have to go. */
static void
add_to_cache(
    struct Scene* s,
    SceneId id)
{
    list_add(s, &s->cached, id);
    s->cached_bytes += SceneSlot_GetById(s, id)->u.asset.bytes;
    while( s->cached_bytes > s->cache_limit_bytes )
    {
        SceneId const oldest = s->cached.first;

        remove_from_cache(s, oldest);
        remove_asset(s, oldest);
    }
}

void
Scene_UnlockAsset(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_ASSET);

    assert(slot->u.asset.locks > 0);
    /* Without data it stays: so the cache is not asked again. */
    if( --slot->u.asset.locks > 0 || slot->u.asset.load != LOAD_ENDED || !slot->u.asset.is_loaded )
        return;
    if( slot->u.asset.cache_id == -id &&
        (!slot->u.asset.recipe || slot->u.asset.recipe->count == 0) )
        remove_asset(s, id);
    else
        add_to_cache(s, id);
}

union SceneData const*
Scene_GetAsset(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = get_slot_in_use(s, id, SLOT_ASSET);

    return slot->is_ready ? &slot->u.asset.data : NULL;
}

bool
Scene_IsMissing(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = get_slot_in_use(s, id, SLOT_ASSET);

    return slot->u.asset.load == LOAD_ENDED && !slot->u.asset.is_loaded;
}

int
Scene_FindSpriteCacheId(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = get_slot_in_use(s, id, SLOT_ASSET);

    return slot->u.asset.kind == SCENE_SPRITE && !slot->u.asset.recipe &&
                   slot->u.asset.cache_id >= 0
               ? slot->u.asset.cache_id
               : -1;
}

struct ToriRS_Task*
Scene_NextMaintenanceTask(struct Scene* s)
{
    assert(s);
    if( !s->free_task_runs && Scene_HasFreeable(s) )
        return CreateTask_SceneDeferredFree(s);
    if( s->commands_suspended && CommandBuffer_CountUnread(&s->to_renderer->buffer) == 0 )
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
            s->queued_textures.first ? &s->queued_textures
            : s->queued_urgent.first && s->urgent_running < SCENE_LOADS_AT_ONCE ? &s->queued_urgent
                                                                                : &s->queued;
        int* const runs = get_running_count(s, wanted);
        SceneId const id = wanted->first;
        struct SceneSlot* slot;

        if( !id || (runs && *runs == SCENE_LOADS_AT_ONCE) )
            return false;
        slot = SceneSlot_GetById(s, id);

        list_remove(s, wanted, id);
        if( slot->u.asset.locks == 0 )
        {
            remove_asset(s, id);
            continue;
        }
        slot->u.asset.load = LOAD_RUNNING;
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
append_ready(
    struct SceneReadyList* filled,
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
report_ready(
    struct Scene* s,
    SceneId id)
{
    enum SceneKind const kind = SceneSlot_GetById(s, id)->u.asset.kind;

    if( kind == SCENE_MODEL )
        append_ready(&s->ready_models, id);
    if( kind == SCENE_MODEL || kind == SCENE_SPRITE )
        append_ready(&s->ready_models_and_sprites, id);
}

SceneId
Scene_TakeReadyModel(struct Scene* s)
{
    struct SceneReadyList* const filled = &s->ready_models;

    assert(s);
    while( filled->count > 0 )
    {
        SceneId const id = filled->ids[--filled->count];
        struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

        /* It may have gone since then, and its id be something else's. */
        if( slot->use == SLOT_ASSET && slot->is_ready && slot->u.asset.kind == SCENE_MODEL )
            return id;
    }
    return 0;
}

SceneId
Scene_TakeReadyModelOrSprite(struct Scene* s)
{
    struct SceneReadyList* const filled = &s->ready_models_and_sprites;

    assert(s);
    while( filled->count > 0 )
    {
        SceneId const id = filled->ids[--filled->count];
        struct SceneSlot const* const slot = SceneSlot_GetById(s, id);

        if( slot->use == SLOT_ASSET &&
            (slot->is_ready || (slot->u.asset.kind == SCENE_SPRITE && Scene_IsMissing(s, id))) )
            return id;
    }
    return 0;
}

void
Scene_LockTextureOnce(
    struct Scene* s,
    int name)
{
    if( name < 0 || name >= TORIDRAW_TEXTURE_ID_CAPACITY || s->texture_locked[name] )
        return;
    s->texture_locked[name] = true;
    Scene_LockAsset(s, SCENE_TEXTURE, name);
}

void
Scene_LockModelTextures(
    struct Scene* s,
    struct ToriDraw_Model const* model)
{
    for( int i = 0; model->face_textures && i < model->face_count; i++ )
        Scene_LockTextureOnce(s, model->face_textures[i]);
}

struct ToriRS_Trigger*
Scene_PendingTexturesTrigger(struct Scene* s)
{
    assert(s);
    return s->textures_pending > 0 ? &s->textures_ready : NULL;
}

/* Near enough for a budget. */
static size_t
measure_asset_bytes(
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
measure_model_size(union SceneData* data)
{
    struct ToriDraw_Model const* const model = ToriDraw_ModelRead(data->model);

    data->posable_model.height = 0;
    data->posable_model.reach = 0;
    for( int i = 0; i < model->vertex_count; i++ )
    {
        int const x = abs(model->vertices_x[i]);
        int const z = abs(model->vertices_z[i]);

        data->posable_model.height = -model->vertices_y[i] > data->posable_model.height
                                         ? -model->vertices_y[i]
                                         : data->posable_model.height;
        data->posable_model.reach = x > data->posable_model.reach ? x : data->posable_model.reach;
        data->posable_model.reach = z > data->posable_model.reach ? z : data->posable_model.reach;
    }
}

struct ModelInstance*
Scene_ListInstances(
    struct Scene const* s,
    SceneId group,
    int* count)
{
    struct SceneSlot const* const slot = SceneSlot_GetById(s, group);
    bool const as_wanted = slot->u.group.vertex_maker == s->needs.vertex_maker;
    struct ModelInstance* things;
    int most = 0;

    assert(slot->use == SLOT_GROUP);
    assert(count);
    for( SceneId at = slot->u.group.instances.first; at; at = SceneSlot_GetById(s, at)->next )
        most++;
    things = ToriMem_Calloc(ToriMem_Scene(), (size_t)most + 1, sizeof(*things));
    assert(things);
    *count = 0;
    for( SceneId at = slot->u.group.instances.first; at; at = SceneSlot_GetById(s, at)->next )
    {
        struct SceneSlot const* const thing = SceneSlot_GetById(s, at);

        if( thing->u.instance.model.kind != TORIDRAWMK_NONE )
            things[(*count)++] =
                (struct ModelInstance){ .id = at,
                                        .model = thing->u.instance.model,
                                        .place = thing->u.instance.place,
                                        .vertices = as_wanted ? thing->u.instance.vertices : NULL };
    }
    return things;
}

void
Scene_SendGroup(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_GROUP);

    if( has_active_renderer(s) )
    {
        struct SceneCommand command = {
            .kind = SCENE_ADD_GROUP,
            .id = id,
            .u.group = { .kind = slot->u.group.kind,
                        .corner = { .x = slot->u.group.corner_x, .z = slot->u.group.corner_z } }
        };
        struct ModelInstance* const things =
            Scene_ListInstances(s, id, &command.u.group.instance_count);

        command.u.group.instances = things;
        write_command(s, &command);
        Scene_FreeWhenDrawn(s, (struct SceneDeferredFree){ .block = things });
    }
    slot->is_sent = true;
    Scene_MarkReady(s, id);
}

/* An asset, now that it is here. */
static void
send_asset(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);
    enum SceneKind const kind = slot->u.asset.kind;

    if( kind == SCENE_SOUND )
        slot->is_sent = write_mixer_command(
            s,
            &(struct MixerCommand){
                .kind = MIXER_ADD_SAMPLES, .id = id, .u.samples = slot->u.asset.data.sound });
    else if( SceneKind_IsSound(kind) )
        slot->is_sent = write_mixer_command(
            s,
            &(struct MixerCommand){
                .kind = MIXER_ADD_SONG, .id = id, .u.song = slot->u.asset.data.song });
    else
        slot->is_sent = s->needs.uploads && SceneKind_IsUploaded(kind);
}

/* It was loaded again (Scene_SetBrightness), and is as large as it was. The renderer takes it up
 * when it draws it, so that it is missing in no picture. */
static void
replace_icon(
    struct Scene* s,
    SceneId id,
    union SceneData const* data)
{
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);

    assert(is_icon(slot));
    slot->u.asset.data = *data;
    ToriDraw_SceneSpriteAdd(s->toridraw_scene, id, data->sprite.frames, data->sprite.count);
    clear_v3_events(s);
    /* Also to one that uploads nothing: it may have made something of the old one. */
    write_command(
        s,
        &(struct SceneCommand){
            .kind = SCENE_ADD_SPRITE, .id = id, .u.add = { .kind = SCENE_SPRITE, .data = *data }
    });
}

bool
Scene_SetAssetData(
    struct Scene* s,
    SceneId id,
    union SceneData const* data)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_ASSET);
    enum SceneKind const kind = slot->u.asset.kind;

    assert(data);
    assert(slot->u.asset.load == LOAD_RUNNING);
    if( slot->u.asset.is_loaded )
    {
        replace_icon(s, id, data);
        return true;
    }
    slot->u.asset.is_loaded = true;
    slot->u.asset.data = *data;
    if( kind == SCENE_MODEL )
        measure_model_size(&slot->u.asset.data);
    slot->u.asset.bytes = measure_asset_bytes(kind, data);
    if( kind == SCENE_SPRITE )
        ToriDraw_SceneSpriteAdd(s->toridraw_scene, id, data->sprite.frames, data->sprite.count);
    if( kind == SCENE_FONT )
        ToriDraw_SceneFontAdd(s->toridraw_scene, id, data->font);
    if( kind == SCENE_TEXTURE )
        ToriDraw_SceneSetTexture(s->toridraw_scene, data->texture.name, data->texture.pixels);
    if( kind == SCENE_MODEL )
        Scene_LockModelTextures(s, ToriDraw_ModelRead(data->model));
    clear_v3_events(s);
    send_asset(s, id);
    if( (s->needs.uploads && SceneKind_IsUploaded(kind)) || Scene_MustWaitForTextures(s, id) )
        return false;
    Scene_MarkReady(s, id);
    return true;
}

void
Scene_EndRequest(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_ASSET);
    int* const runs = get_running_count(s, find_queue(s, slot->u.asset.kind));

    assert(slot->u.asset.load == LOAD_RUNNING);
    slot->u.asset.load = LOAD_ENDED;
    if( runs )
        --*runs;
    if( !slot->u.asset.is_loaded )
    {
        remove_pending_texture(s, slot);
        if( slot->u.asset.kind == SCENE_SPRITE )
            report_ready(s, id);
    }
    if( slot->u.asset.is_outdated )
    {
        slot->u.asset.is_outdated = false;
        queue_again(s, id);
    }
    else if( slot->u.asset.locks == 0 && slot->u.asset.is_loaded )
        add_to_cache(s, id);
}

bool
Scene_SetBrightness(
    struct Scene* s,
    int percent)
{
    assert(s);
    if( !ToriDraw_SetBrightness(percent) )
        return false;
    ToriDraw_SceneApplyBrightness(s->toridraw_scene);
    clear_v3_events(s);
    write_id_command(s, SCENE_BRIGHTNESS, 0);
    for( SceneId id = 1; id < s->slot_count; id++ )
    {
        struct SceneSlot* const slot = SceneSlot_GetById(s, id);

        if( slot->use != SLOT_ASSET || !is_icon(slot) || !slot->u.asset.is_loaded )
            continue; /* one that waits is drawn with the new ones */
        if( slot->u.asset.load == LOAD_RUNNING )
            slot->u.asset.is_outdated = true;
        else if( slot->u.asset.load == LOAD_ENDED )
        {
            if( slot->u.asset.locks > 0 )
                queue_again(s, id);
            else
            {
                remove_from_cache(s, id);
                remove_asset(s, id);
            }
        }
    }
    return true;
}

/* Its number is one that no asset of the cache has. */
static SceneId
add_locked_asset(
    struct Scene* s,
    enum SceneKind kind,
    union SceneData const* data)
{
    /* What says that a model is a body. */
    static struct SceneRecipe const nothing = { 0 };
    SceneId const id = allocate_slot(s, SLOT_ASSET);
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);
    SceneId* const row = find_asset_row(s, kind, -id);

    slot->u.asset.kind = kind;
    slot->u.asset.cache_id = -id;
    slot->u.asset.recipe = kind == SCENE_MODEL ? copy_recipe(&nothing) : NULL;
    slot->u.asset.locks = 1;
    slot->u.asset.load = LOAD_RUNNING;
    slot->u.asset.next_in_row = *row;
    *row = id;
    /* A sprite that was made is seen in the picture for which it was made: the renderer takes it up
     * when it draws it. */
    if( !Scene_SetAssetData(s, id, data) )
    {
        write_command(
            s,
            &(struct SceneCommand){
                .kind = SCENE_ADD_SPRITE, .id = id, .u.add = { .kind = kind, .data = *data }
        });
        Scene_MarkReady(s, id);
    }
    slot->u.asset.load = LOAD_ENDED;
    return id;
}

SceneId
Scene_AddLockedSprite(
    struct Scene* s,
    struct ToriDraw_Sprite* sprite)
{
    return Scene_AddLockedSpriteFrames(s, &sprite, 1);
}

SceneId
Scene_AddLockedSpriteFrames(
    struct Scene* s,
    struct ToriDraw_Sprite* const* frames,
    int count)
{
    union SceneData data = { .sprite = { .count = count } };

    assert(s);
    assert(frames);
    assert(count > 0);
    data.sprite.frames =
        TORIDRAW_MALLOC((size_t)count * sizeof(*data.sprite.frames)); /* v3's scene frees it */
    assert(data.sprite.frames);
    for( int i = 0; i < count; i++ )
    {
        assert(frames[i]);
        data.sprite.frames[i] = frames[i];
    }
    return add_locked_asset(s, SCENE_SPRITE, &data);
}

SceneId
Scene_AddLockedModel(
    struct Scene* s,
    struct ToriDraw_Model* model)
{
    assert(s);
    assert(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return add_locked_asset(
        s, SCENE_MODEL, &(union SceneData){ .model = ToriDraw_ModelHandleOwned(model) });
}

void
Scene_MarkReady(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_GetById(s, id);

    assert(!slot->is_ready);
    slot->is_ready = true;
    if( slot->use == SLOT_ASSET )
    {
        remove_pending_texture(s, slot);
        report_ready(s, id);
        return;
    }
    assert(slot->use == SLOT_GROUP);
    for( SceneId at = slot->u.group.instances.first; at; at = SceneSlot_GetById(s, at)->next )
        SceneSlot_GetById(s, at)->u.instance.vertices = NULL;
    if( slot->u.group.is_shown )
        write_id_command(s, SCENE_SHOW_GROUP, id);
}

struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s)
{
    assert(s);
    s->commands_suspended = false;
    if( has_active_renderer(s) )
        write_reset_command(s);
    for( SceneId id = 1; id < s->slot_count; id++ )
    {
        struct SceneSlot* const slot = SceneSlot_GetById(s, id);

        if( slot->use == SLOT_GROUP )
        {
            slot->is_sent = false;
            slot->is_ready = false;
        }
        if( slot->use != SLOT_ASSET || !SceneKind_IsUploaded(slot->u.asset.kind) )
            continue;
        slot->is_sent = slot->u.asset.is_loaded && s->needs.uploads;
        if( slot->is_ready && slot->is_sent )
        {
            slot->is_ready = false;
            if( slot->u.asset.kind == SCENE_TEXTURE )
                add_pending_texture(s, slot);
        }
        /* One that is on its way is filled by its Task. */
    }
    return CreateTask_SceneUploadAll(s);
}

/* ---- groups ---- */

SceneId
Scene_BeginGroup(
    struct Scene* s,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    SceneId id;

    assert(s);
    if( kind == SCENE_GROUP_STATIC )
        assert(corner);
    else
        assert(!corner);
    id = allocate_slot(s, SLOT_GROUP);
    SceneSlot_GetById(s, id)->u.group.kind = kind;
    if( kind == SCENE_GROUP_STATIC )
    {
        SceneSlot_GetById(s, id)->u.group.corner_x = corner->x;
        SceneSlot_GetById(s, id)->u.group.corner_z = corner->z;
    }
    return id;
}

SceneId
Scene_AddToGroup(
    struct Scene* s,
    SceneId group,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);
    struct SceneSlot* thing;
    SceneId id;

    assert(place);
    assert(slot->u.group.kind == SCENE_GROUP_DYNAMIC || !slot->u.group.is_complete);
    Scene_LockModelTextures(s, ToriDraw_ModelRead(model));
    id = allocate_slot(s, SLOT_INSTANCE);
    thing = SceneSlot_GetById(s, id);
    thing->u.instance.group = group;
    thing->u.instance.model = model;
    thing->u.instance.place = *place;
    list_add(s, &slot->u.group.instances, id);
    if( slot->is_sent )
        write_instance_command(s, SCENE_ADD_INSTANCE, id);
    return id;
}

void
Scene_SetInstanceVertices(
    struct Scene* s,
    SceneId id,
    int vertex_maker,
    void const* vertices)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_INSTANCE);
    struct SceneSlot* const group = SceneSlot_GetById(s, slot->u.instance.group);

    assert(vertices);
    assert(vertex_maker > 0);
    assert(!group->u.group.is_complete);
    assert(group->u.group.vertex_maker == 0 || group->u.group.vertex_maker == vertex_maker);
    group->u.group.vertex_maker = vertex_maker;
    slot->u.instance.vertices = vertices;
}

void
Scene_SetGroupHash(
    struct Scene* s,
    SceneId group,
    uint64_t content)
{
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    assert(slot->u.group.kind == SCENE_GROUP_STATIC);
    assert(!slot->u.group.is_complete);
    slot->u.group.content_hash = content;
}

void
Scene_EndGroup(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    assert(!slot->u.group.is_complete);
    slot->u.group.is_complete = true;
    /* Else it is told by its upload. */
    if( slot->u.group.kind == SCENE_GROUP_DYNAMIC || !s->needs.uploads )
        Scene_SendGroup(s, group);
}

void
Scene_ShowGroup(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    assert(slot->u.group.is_complete);
    assert(!slot->u.group.is_shown);
    slot->u.group.is_shown = true;
    if( slot->is_ready )
        write_id_command(s, SCENE_SHOW_GROUP, group);
}

static void
remove_group(
    struct Scene* s,
    SceneId group,
    enum SceneCommandKind how)
{
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    if( slot->upload_task )
        SceneUpload_CancelTask(slot->upload_task);
    /* The renderer may have a part of it. */
    if( slot->is_sent || slot->upload_task )
        write_id_command(s, how, group);
    for( SceneId id = slot->u.group.instances.first; id; id = SceneSlot_GetById(s, id)->next )
        SceneSlot_GetById(s, id)->use = SLOT_FREE_PENDING;
    slot->use = SLOT_FREE_PENDING;
    Scene_FreeWhenDrawn(s, (struct SceneDeferredFree){ .id = group, .slot_use = SLOT_GROUP });
}

void
Scene_RemoveGroup(
    struct Scene* s,
    SceneId group)
{
    remove_group(s, group, SCENE_REMOVE_GROUP);
}

void
Scene_ReleaseGroup(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot const* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    remove_group(
        s,
        group,
        slot->is_ready && slot->u.group.content_hash ? SCENE_RELEASE_GROUP : SCENE_REMOVE_GROUP);
}

void
Scene_SetInstanceModel(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_INSTANCE);
    struct SceneSlot const* const group = SceneSlot_GetById(s, slot->u.instance.group);
    struct ToriDraw_ModelHandle const before = slot->u.instance.model;

    assert(place);
    assert(group->u.group.kind == SCENE_GROUP_DYNAMIC);
    assert(!slot->u.instance.is_shown);
    slot->u.instance.model = model;
    slot->u.instance.place = *place;
    if( group->is_sent )
        write_instance_command(s, SCENE_UPDATE_INSTANCE, id);
    if( ToriDraw_ModelRead(before) == ToriDraw_ModelRead(model) )
        return;
    Scene_LockModelTextures(s, ToriDraw_ModelRead(model));
    Scene_FreeWhenDrawn(s, (struct SceneDeferredFree){ .model = before });
}

SceneId
ModelInstance_New(
    struct Scene* s,
    SceneId group)
{
    SceneId const id = allocate_slot(s, SLOT_INSTANCE);
    struct SceneSlot* const slot = get_slot_in_use(s, group, SLOT_GROUP);

    assert(slot->u.group.kind == SCENE_GROUP_DYNAMIC);
    SceneSlot_GetById(s, id)->u.instance.group = group;
    list_add(s, &slot->u.group.instances, id);
    return id;
}

/* The instance shows this model, which stays the caller's (NULL: the same as before), at
 * `place`. Returns what it shows. */
struct ToriDraw_Model const*
ModelInstance_SetModel(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_Model const* model,
    struct ToriDraw_Position const* place)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_INSTANCE);
    bool const told = SceneSlot_GetById(s, slot->u.instance.group)->is_sent;
    bool const first = slot->u.instance.model.kind == TORIDRAWMK_NONE;
    bool const stays = !model && memcmp(place, &slot->u.instance.place, sizeof(*place)) == 0;

    /* A handle that says "written by its owner"; the renderer only reads. */
    if( model )
        slot->u.instance.model = ToriDraw_ModelHandleOwned((struct ToriDraw_Model*)model);
    slot->u.instance.place = *place;
    /* With no model yet there is nothing to be told of. */
    if( told && slot->u.instance.model.kind != TORIDRAWMK_NONE && (first || !stays) )
        write_instance_command(s, first ? SCENE_ADD_INSTANCE : SCENE_UPDATE_INSTANCE, id);
    return ToriDraw_ModelRead(slot->u.instance.model);
}

void
Scene_RemoveInstance(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = get_slot_in_use(s, id, SLOT_INSTANCE);
    struct SceneSlot* const group = SceneSlot_GetById(s, slot->u.instance.group);

    if( slot->u.instance.is_shown )
        ModelInstance_RemoveMerged(s, id);
    group->u.group.content_hash = 0;
    if( group->upload_task )
        SceneUpload_RemoveInstance(group->upload_task, id);
    if( (group->is_sent || group->upload_task) && slot->u.instance.model.kind != TORIDRAWMK_NONE )
        write_id_command(s, SCENE_REMOVE, id);
    list_remove(s, &group->u.group.instances, id);
    slot->use = SLOT_FREE_PENDING;
    Scene_FreeWhenDrawn(s, (struct SceneDeferredFree){ .id = id, .slot_use = SLOT_INSTANCE });
}

/* ---- sound ---- */

void
Scene_SetVolume(
    struct Scene* s,
    enum ToriRS_AudioBus bus,
    int volume)
{
    assert(s);
    (void)write_mixer_command(
        s,
        &(struct MixerCommand){
            .kind = MIXER_SET_BUS_VOLUME, .u.volume = { .bus = bus, .level = volume }
    });
}

void
Scene_PlayVoice(
    struct Scene* s,
    int voice,
    struct SceneVoiceSettings const* how)
{
    assert(s);
    assert(how);
    assert(Scene_GetAsset(s, how->sound));
    (void)write_mixer_command(
        s, &(struct MixerCommand){ .kind = MIXER_PLAY_VOICE, .voice = voice, .u.settings = *how });
}

void
Scene_ChangeVoice(
    struct Scene* s,
    int voice,
    struct SceneVoiceSettings const* how)
{
    assert(s);
    assert(how);
    (void)write_mixer_command(
        s,
        &(struct MixerCommand){ .kind = MIXER_CHANGE_VOICE, .voice = voice, .u.settings = *how });
}

void
Scene_StopVoice(
    struct Scene* s,
    int voice)
{
    assert(s);
    (void)write_mixer_command(
        s, &(struct MixerCommand){ .kind = MIXER_STOP_VOICE, .voice = voice });
}

struct ToriDraw_Scene*
Scene_GetToriDrawScene(struct Scene* s)
{
    assert(s);
    return s->toridraw_scene;
}

bool
Scene_FindInstance(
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
    slot = SceneSlot_GetById(s, id);
    if( slot->use != SLOT_INSTANCE || slot->u.instance.model.kind == TORIDRAWMK_NONE )
        return false;
    *model = slot->u.instance.model;
    *place = slot->u.instance.place;
    return true;
}
