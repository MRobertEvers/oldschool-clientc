/* The ids, the groups, and what is told of them. load.c has the Tasks. */
#include "engine/cache_provider.h"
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

void
Scene_SetRenderer(
    struct Scene* s,
    struct SceneRenderer const* renderer)
{
    assert(s);
    assert(renderer);
    assert(!renderer->parts || renderer->bake);
    assert(!renderer->parts || renderer->buffer);
    assert(!renderer->parts || renderer->send);
    s->renderer = *renderer;
}

struct Scene*
Scene_New(
    struct CacheProvider* provider,
    struct SceneRenderer const* renderer,
    struct SceneMixer const* mixer,
    int model_vertices,
    size_t keep_bytes)
{
    struct Scene* const s = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*s));

    assert(s);
    assert(provider);
    assert(mixer);
    s->provider = provider;
    Scene_SetRenderer(s, renderer);
    s->mixer = *mixer;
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
    return s;
}

/* Scene has told the renderer itself, so what v3's scene wrote down for it goes at once. */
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
        SceneSong_Free(data->song);
        break;
    case SCENE_KINDS:
        assert(0 && "not a kind");
    }
    let_v3_forget(s);
}

static void
tell_removed(
    struct Scene* s,
    SceneId id,
    bool sound)
{
    if( sound && s->mixer.removed )
        s->mixer.removed(s->mixer.user, id);
    if( !sound && s->renderer.removed )
        s->renderer.removed(s->renderer.user, id);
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

/* A body's model is told of by what shows it. */
static bool
is_body_model(struct SceneSlot const* slot)
{
    return slot->use == SLOT_ASSET && slot->u.asset.recipe && slot->u.asset.kind == SCENE_MODEL;
}

bool
Scene_WaitsForTextures(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);
    bool const bakes =
        slot->use == SLOT_GROUP
            ? slot->u.group.kind == SCENE_STILL && slot->u.group.ended
            : slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_MODEL && !slot->u.asset.recipe;

    return s->textures_coming > 0 && s->renderer.parts && bakes && !slot->up && slot->sent == 0 &&
           s->part.id != id;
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

/* The part of it that is on its way goes nowhere. */
static void
part_forget(
    struct Scene* s,
    SceneId id)
{
    if( s->part.id == id )
        s->part.id = 0;
}

static void
asset_free(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);
    SceneId* at = row_of(s, slot->u.asset.kind, slot->u.asset.cache_id);

    part_forget(s, id);
    texture_came(s, slot);
    if( slot->told )
        tell_removed(s, id, SceneKind_IsSound(slot->u.asset.kind));
    if( slot->u.asset.here )
        free_data(s, id, slot);
    while( *at != id )
        at = &SceneSlot_Get(s, *at)->u.asset.next_of_row;
    *at = slot->u.asset.next_of_row;
    ToriMem_Free(ToriMem_Scene(), slot->u.asset.recipe);
    slot_free(s, id);
}

static void
thing_free(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot const* const slot = slot_used(s, id, SLOT_THING);

    if( slot->u.thing.shown )
        SceneShown_Free(s, slot->u.thing.shown);
    else
        ToriDraw_ModelHandleFree(slot->u.thing.model);
    slot_free(s, id);
}

void
Scene_Free(struct Scene* s)
{
    if( !s )
        return;
    ToriMem_Free(ToriMem_Scene(), s->filled_models.ids);
    ToriMem_Free(ToriMem_Scene(), s->filled_models_and_sprites.ids);
    if( s->renderer.cleared )
        s->renderer.cleared(s->renderer.user);
    s->renderer = (struct SceneRenderer){ 0 };
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_Get(s, id)->use == SLOT_THING )
            thing_free(s, id);
    for( SceneId id = 1; id < s->slot_count; id++ )
        if( SceneSlot_Get(s, id)->use == SLOT_ASSET )
            asset_free(s, id);
    ToriRS_Trigger_Retire(&s->textures_here);
    ToriDraw_SceneFree(s->drawn);
    for( int i = 0; i < s->page_count; i++ )
        ToriMem_Free(ToriMem_Scene(), s->pages[i]);
    ToriMem_Free(ToriMem_Scene(), s->pages);
    ToriMem_Free(ToriMem_Scene(), s);
}

/* ---- lock and unlock ---- */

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
    list_add(s, kind == SCENE_TEXTURE ? &s->wanted_textures : &s->wanted, id);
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
    enum SceneKind kind = SCENE_MODEL;

    assert(s);
    assert(recipe);
    for( int i = 0; i < recipe->count; i++ )
        number = (number ^ (uint32_t)recipe->words[i]) * 16777619u;
    for( int i = 0; i < recipe->count; i += 1 + k_scene_step_numbers[recipe->words[i]] )
        if( recipe->words[i] == STEP_ICON )
            kind = SCENE_SPRITE;
    return lock(s, kind, (int)number, recipe);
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
Scene_NextLoad(struct Scene* s)
{
    assert(s);
    for( ;; )
    {
        bool const texture = s->wanted_textures.first != 0;
        struct SceneList* const wanted = texture ? &s->wanted_textures : &s->wanted;
        SceneId const id = wanted->first;
        struct SceneSlot* slot;

        if( !id || (!texture && s->loads_running == SCENE_LOADS_AT_ONCE) )
            return NULL;
        slot = SceneSlot_Get(s, id);

        list_take(s, wanted, id);
        if( slot->u.asset.locks == 0 )
        {
            asset_free(s, id);
            continue;
        }
        slot->u.asset.load = LOAD_RUNS;
        s->loads_running += !texture;
        return CreateTask_SceneLoad(s, id);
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
        bytes = SceneSong_Bytes(data->song);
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

static void
tell_group(
    struct Scene const* s,
    SceneId id,
    struct SceneSlot const* group)
{
    struct SceneRenderer const* const r = &s->renderer;

    if( r->group_begin )
        r->group_begin(
            r->user,
            id,
            group->u.group.kind,
            group->u.group.kind == SCENE_STILL ? &group->u.group.corner : NULL);
    for( SceneId at = group->u.group.things.first; r->group_add && at;
         at = SceneSlot_Get(s, at)->next )
    {
        struct SceneSlot const* const thing = SceneSlot_Get(s, at);

        if( thing->u.thing.model.kind == TORIDRAWMK_NONE )
            continue;
        r->group_add(r->user, id, at, thing->u.thing.model, &thing->u.thing.place);
        if( thing->u.thing.baked && r->baked )
            r->baked(r->user, at, thing->u.thing.baked);
    }
    if( r->group_end )
        r->group_end(r->user, id);
}

static void
tell(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);

    if( is_body_model(slot) )
        return;
    slot->told = true;
    if( slot->use == SLOT_GROUP )
        tell_group(s, id, slot);
    else if( slot->u.asset.kind == SCENE_SOUND )
    {
        if( s->mixer.samples )
            s->mixer.samples(s->mixer.user, id, slot->u.asset.data.sound);
    }
    else if( SceneKind_IsSound(slot->u.asset.kind) )
    {
        if( s->mixer.song )
            s->mixer.song(s->mixer.user, id, slot->u.asset.data.song);
    }
    else if( s->renderer.added )
        s->renderer.added(s->renderer.user, id, slot->u.asset.kind, &slot->u.asset.data);
}

void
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
    tell(s, id);
}

void
Scene_LoadEnded(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_ASSET);

    assert(slot->u.asset.load == LOAD_RUNS);
    slot->u.asset.load = LOAD_ENDED;
    s->loads_running -= slot->u.asset.kind != SCENE_TEXTURE;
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
    /* What says that a model is a body, and the renderer is not told of it. */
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
    Scene_FillAsset(s, id, data);
    slot->u.asset.load = LOAD_ENDED;
    slot->up = true; /* neither needs an upload */
    note_filled(s, id);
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

/* ---- to the GPU ---- */

/* All of it is there. */
static void
came_up(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);

    slot->up = true;
    if( slot->use == SLOT_ASSET )
    {
        texture_came(s, slot);
        note_filled(s, id);
    }
    for( SceneId at = slot->use == SLOT_GROUP ? slot->u.group.things.first : 0; at;
         at = SceneSlot_Get(s, at)->next )
        SceneSlot_Get(s, at)->u.thing.baked = NULL;
    if( slot->use == SLOT_GROUP && slot->u.group.shown && s->renderer.group_show )
        s->renderer.group_show(s->renderer.user, id);
}

/* What it was cut into. It is told. */
static int
parts_of(
    struct Scene const* s,
    SceneId id,
    struct ScenePart const** out_parts)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);

    if( !s->renderer.parts || is_body_model(slot) ||
        (slot->use == SLOT_ASSET && SceneKind_IsSound(slot->u.asset.kind)) ||
        (slot->use == SLOT_GROUP && slot->u.group.kind == SCENE_MOVING) )
        return 0;
    return s->renderer.parts(s->renderer.user, id, out_parts);
}

/* Its next part is begun, or there is none left. */
static void
part_begin(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = SceneSlot_Get(s, id);
    struct ScenePart const* parts = NULL;
    int count;

    if( !slot->told )
        tell(s, id);
    count = parts_of(s, id, &parts);
    assert(slot->sent <= count);
    if( slot->sent == count )
    {
        came_up(s, id);
        return;
    }
    assert(parts);
    if( parts[slot->sent].vertices == 0 )
        return; /* flat_part */
    s->part.id = id;
    s->part.at = slot->sent;
    s->part.size = parts[slot->sent];
    s->part.baked = 0;
    s->part.has_buffer = false;
}

static struct ToriRS_Unit
upload_of(struct ScenePart const* part)
{
    return (struct ToriRS_Unit){ LEDGER_UPLOAD, part->bytes / 1024 + 64 };
}

/* Its next part, if there is nothing to bake in it: that one needs no scratch, and waits for no
 * other's part. For hundreds of sprites come at once at a login. NULL: it is not so. */
static struct ScenePart const*
flat_part(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);
    struct ScenePart const* parts = NULL;

    if( !slot->told || slot->sent == parts_of(s, id, &parts) || parts[slot->sent].vertices > 0 )
        return NULL;
    return &parts[slot->sent];
}

/* amount 0: nothing. */
static struct ToriRS_Unit
next_piece(
    struct Scene const* s,
    SceneId id)
{
    struct SceneSlot const* const slot = SceneSlot_Get(s, id);
    struct ScenePart const* flat;
    uint32_t left;

    if( slot->up || !((slot->use == SLOT_ASSET && slot->u.asset.here) ||
                      (slot->use == SLOT_GROUP && slot->u.group.ended)) )
        return (struct ToriRS_Unit){ 0 };
    flat = flat_part(s, id);
    if( flat )
        return upload_of(flat);
    /* One part at a time, to its send. So whoever has the turn goes on with that one, and none
     * waits. */
    if( !s->part.id )
        return (struct ToriRS_Unit){ LEDGER_SMALL, 1 };
    left = s->part.size.vertices - s->part.baked;
    if( left > 0 )
        return (struct ToriRS_Unit){ LEDGER_BAKE, left < BAKE_AT_MOST ? left : BAKE_AT_MOST };
    if( !s->part.has_buffer )
        return (struct ToriRS_Unit){ LEDGER_BUFFER, 1 };
    return upload_of(&s->part.size);
}

/* False: the renderer cannot now. */
static bool
do_piece(
    struct Scene* s,
    SceneId id,
    struct ToriRS_Unit const* piece)
{
    struct SceneRenderer const* const r = &s->renderer;

    if( piece->kind == LEDGER_SMALL )
        part_begin(s, id);
    else if( flat_part(s, id) )
    {
        struct SceneSlot* const slot = SceneSlot_Get(s, id);
        struct ScenePart const* parts;

        if( !r->send(r->user, id, slot->sent) )
            return false;
        if( ++slot->sent == parts_of(s, id, &parts) )
            came_up(s, id);
    }
    else if( piece->kind == LEDGER_BAKE )
    {
        r->bake(r->user, s->part.id, s->part.at, s->part.baked, piece->amount);
        s->part.baked += piece->amount;
    }
    else if( piece->kind == LEDGER_BUFFER )
        return s->part.has_buffer = r->buffer(r->user, s->part.id, s->part.at);
    else
    {
        if( !r->send(r->user, s->part.id, s->part.at) )
            return false;
        SceneSlot_Get(s, s->part.id)->sent++;
        s->part.id = 0;
    }
    return true;
}

bool
Scene_UploadNext(
    struct Scene* s,
    SceneId id,
    struct ToriRS_Unit* piece)
{
    struct ToriRS_Unit const next = next_piece(s, id);

    assert(piece);
    /* Another one may have done meanwhile what this one had room for. */
    if( next.amount > 0 && next.kind == piece->kind && next.amount == piece->amount &&
        !do_piece(s, id, piece) )
        *piece = (struct ToriRS_Unit){ LEDGER_NO_KIND, 1 };
    else
        *piece = next_piece(s, id);
    return piece->amount > 0;
}

struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s)
{
    assert(s);
    if( s->renderer.cleared )
        s->renderer.cleared(s->renderer.user);
    s->part.id = 0;
    for( SceneId id = 1; id < s->slot_count; id++ )
    {
        struct SceneSlot* const slot = SceneSlot_Get(s, id);

        if( is_body_model(slot) ||
            (slot->use == SLOT_ASSET && SceneKind_IsSound(slot->u.asset.kind)) )
            continue;
        if( slot->up && slot->use == SLOT_ASSET && slot->u.asset.kind == SCENE_TEXTURE )
            texture_comes(s, slot);
        slot->told = false;
        slot->up = false;
        slot->sent = 0;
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
    if( slot->told && s->renderer.group_add )
        s->renderer.group_add(s->renderer.user, group, id, model, place);
    return id;
}

void
Scene_SetVertices(
    struct Scene* s,
    SceneId id,
    void const* vertices)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);

    assert(vertices);
    assert(!SceneSlot_Get(s, slot->u.thing.group)->u.group.ended);
    slot->u.thing.baked = vertices;
}

void
Scene_GroupEnd(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot* const slot = slot_used(s, group, SLOT_GROUP);

    assert(!slot->u.group.ended);
    slot->u.group.ended = true;
    tell(s, group);
    if( slot->u.group.kind == SCENE_MOVING )
        came_up(s, group);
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
        came_up(s, group);
}

void
Scene_GroupDrop(
    struct Scene* s,
    SceneId group)
{
    struct SceneSlot const* const slot = slot_used(s, group, SLOT_GROUP);
    SceneId next;

    part_forget(s, group);
    if( slot->told && s->renderer.group_drop )
        s->renderer.group_drop(s->renderer.user, group);
    for( SceneId id = slot->u.group.things.first; id; id = next )
    {
        next = SceneSlot_Get(s, id)->next;
        thing_free(s, id);
    }
    slot_free(s, group);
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
    if( group->told && s->renderer.posed )
        s->renderer.posed(s->renderer.user, id, model, place);
    if( ToriDraw_ModelRead(before) == ToriDraw_ModelRead(model) )
        return;
    Scene_LockTextures(s, ToriDraw_ModelRead(model));
    ToriDraw_ModelHandleFree(before);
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
    SceneId const group = slot->u.thing.group;
    bool const first = slot->u.thing.model.kind == TORIDRAWMK_NONE;
    bool const stays = !model && memcmp(place, &slot->u.thing.place, sizeof(*place)) == 0;

    /* A handle that says "written by its owner"; whoever is told only reads. */
    if( model )
        slot->u.thing.model = ToriDraw_ModelHandleOwned((struct ToriDraw_Model*)model);
    slot->u.thing.place = *place;
    if( SceneSlot_Get(s, group)->told && first && s->renderer.group_add )
        s->renderer.group_add(s->renderer.user, group, id, slot->u.thing.model, place);
    if( SceneSlot_Get(s, group)->told && !first && !stays && s->renderer.posed )
        s->renderer.posed(s->renderer.user, id, slot->u.thing.model, place);
    return ToriDraw_ModelRead(slot->u.thing.model);
}

void
Scene_Remove(
    struct Scene* s,
    SceneId id)
{
    struct SceneSlot* const slot = slot_used(s, id, SLOT_THING);
    struct SceneSlot* const group = SceneSlot_Get(s, slot->u.thing.group);

    if( group->told && slot->u.thing.model.kind != TORIDRAWMK_NONE )
        tell_removed(s, id, false);
    list_take(s, &group->u.group.things, id);
    thing_free(s, id);
}

/* ---- sound ---- */

void
Scene_SetVolume(
    struct Scene* s,
    enum ToriRS_AudioBus bus,
    int volume)
{
    assert(s);
    if( s->mixer.volume )
        s->mixer.volume(s->mixer.user, bus, volume);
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
    if( s->mixer.play )
        s->mixer.play(s->mixer.user, voice, how);
}

void
Scene_ChangeVoice(
    struct Scene* s,
    int voice,
    struct SceneHow const* how)
{
    assert(s);
    assert(how);
    if( s->mixer.change )
        s->mixer.change(s->mixer.user, voice, how);
}

void
Scene_StopVoice(
    struct Scene* s,
    int voice)
{
    assert(s);
    if( s->mixer.stop )
        s->mixer.stop(s->mixer.user, voice);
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
