#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_texture_decode.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/store_read.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/proctex/proctex_generator.h"
#include "engine/texture_palette_bake.h"
#include "engine/torirs_types.h"

#include "datatypes/dat2_proctexture.h"

#include "asyncio.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct Task_Dat2TextureLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int texture_id;
    /* The sprite-backed system's: its layers, decoded and laid over each other. */
    struct CoopJob job;
    struct StoreRead read;
    /** A program's sprites still loading. */
    int pending;
    struct RSCache_Dat2ProcTexture* proc_def;

    /* Procedural dependency closure, walked one item per await. Both are worklists that grow
     * while being walked: resolving a texture dependency can introduce further texture and
     * sprite dependencies of its own. */
    int dep_textures[64];
    int dep_texture_count;
    int dep_texture_cursor;
    int dep_sprites[64];
    int dep_sprite_count;
    /*
     * The id currently being awaited, per worklist.
     *
     * These MUST be task state, not locals. A PT_YIELD resumes at the yield statement with the
     * frame's locals gone, so an id read before the await is garbage after it — and the garbage
     * was silently used as the key the decoded program got stored under, so every later lookup
     * missed and texture_source/sprite_source refused. Same gotcha the loop cursors above exist
     * for; it just bites harder here because the corrupted value is a cache key rather than an
     * index that would trip a bounds check.
     */
    int dep_texture_id;
};

/* Size procedural textures are baked at. The material's `small` flag selects 64 in the
 * reference; we bake everything at 128 to match what the sprite-backed path already does, so
 * the scene texture map stays homogeneous. */
#define PROCTEX_BAKE_SIZE 128

/* --- dependency caches ----------------------------------------------------------------- */

static struct RSCache_Dat2ProcTexture*
proctex_program_get(
    struct Dat2BuildCache* bc,
    int texture_id)
{
    if( !bc->proctex_programs || texture_id < 0 || texture_id >= bc->proctex_program_capacity )
        return NULL;
    return bc->proctex_programs[texture_id];
}

static void
proctex_program_put(
    struct Dat2BuildCache* bc,
    int texture_id,
    struct RSCache_Dat2ProcTexture* program)
{
    if( texture_id < 0 || texture_id > 0xFFFF )
    {
        RSCache_Dat2ProcTextureFree(program);
        return;
    }
    if( texture_id >= bc->proctex_program_capacity )
    {
        int want = texture_id + 64;
        struct RSCache_Dat2ProcTexture** grown =
            ToriMem_Realloc(ToriMem_Assets(), bc->proctex_programs, (size_t)want * sizeof(*grown));
        memset(
            grown + bc->proctex_program_capacity,
            0,
            (size_t)(want - bc->proctex_program_capacity) * sizeof(*grown));
        bc->proctex_programs = grown;
        bc->proctex_program_capacity = want;
    }
    if( bc->proctex_programs[texture_id] )
        RSCache_Dat2ProcTextureFree(bc->proctex_programs[texture_id]);
    bc->proctex_programs[texture_id] = program;
}

static struct Dat2ProcTexSprite*
proctex_sprite_get(
    struct Dat2BuildCache* bc,
    int sprite_id)
{
    for( int i = 0; i < bc->proctex_sprite_count; i++ )
        if( bc->proctex_sprites[i].sprite_id == sprite_id )
            return &bc->proctex_sprites[i];
    return NULL;
}

static void
proctex_sprite_put(
    struct Dat2BuildCache* bc,
    int sprite_id,
    int32_t* argb,
    int width,
    int height)
{
    if( bc->proctex_sprite_count == bc->proctex_sprite_capacity )
    {
        int want = bc->proctex_sprite_capacity ? bc->proctex_sprite_capacity * 2 : 32;
        struct Dat2ProcTexSprite* grown =
            ToriMem_Realloc(ToriMem_Assets(), bc->proctex_sprites, (size_t)want * sizeof(*grown));
        bc->proctex_sprites = grown;
        bc->proctex_sprite_capacity = want;
    }
    bc->proctex_sprites[bc->proctex_sprite_count].sprite_id = sprite_id;
    bc->proctex_sprites[bc->proctex_sprite_count].argb = argb;
    bc->proctex_sprites[bc->proctex_sprite_count].width = width;
    bc->proctex_sprites[bc->proctex_sprite_count].height = height;
    bc->proctex_sprite_count++;
}

/* --- generator resolvers ---------------------------------------------------------------- */

/*
 * Both resolvers read only from the caches above, which the task has already populated by
 * awaiting the dependency closure. They never trigger IO: the generator runs synchronously
 * inside one protothread step, so a blocking load here is not expressible.
 */
static bool
proctex_resolve_sprite(
    void* user,
    int sprite_id,
    const int32_t** out_argb,
    int* out_width,
    int* out_height)
{
    struct Dat2BuildCache* bc = user;
    struct Dat2ProcTexSprite* sprite = proctex_sprite_get(bc, sprite_id);

    if( !sprite || !sprite->argb )
        return false;
    *out_argb = sprite->argb;
    *out_width = sprite->width;
    *out_height = sprite->height;
    return true;
}

static struct ToriRS_Texture*
proctex_bake(
    const struct RSCache_Dat2ProcTexture* def,
    const struct RSCache_Dat2MaterialTable* materials,
    struct Dat2BuildCache* bc,
    int texture_id,
    int size);

/*
 * A nested texture source. Renders the dependency's own program on demand and memoises the
 * ARGB result on the buildcache as a pseudo-sprite, so a texture referenced by several others
 * is evaluated once.
 *
 * Brightness is **1.0**, not the 0.8 used for the final image: a nested texture is an
 * intermediate signal feeding more operations, and gamma-correcting it here would apply the
 * curve twice. The reference passes 1.0 for the same reason.
 */
static bool
proctex_resolve_texture(
    void* user,
    int texture_id,
    int size,
    const int32_t** out_argb)
{
    struct Dat2BuildCache* bc = user;
    /* Keyed in the sprite cache under a namespace that cannot collide with a real sprite id. */
    int cache_key = 0x1000000 + (texture_id << 8) + (size & 0xFF);
    struct Dat2ProcTexSprite* cached = proctex_sprite_get(bc, cache_key);
    struct RSCache_Dat2ProcTexture* program;
    struct ProcTexGenerator* gen;
    int32_t* pixels;
    int unsupported = 0;

    if( cached )
    {
        if( !cached->argb )
            return false;
        *out_argb = cached->argb;
        return true;
    }

    program = proctex_program_get(bc, texture_id);
    if( !program || !ProcTexGenerator_IsFullySupported(program, NULL) )
    {
        /* Memoise the failure too, so a broken dependency is not retried per scanline. */
        proctex_sprite_put(bc, cache_key, NULL, 0, 0);
        return false;
    }

    pixels = ToriMem_Calloc(ToriMem_Assets(), (size_t)size * (size_t)size, sizeof(*pixels));
    assert(pixels);

    gen = ProcTexGenerator_New(proctex_resolve_sprite, proctex_resolve_texture, bc);
    if( !gen )
    {
        ToriMem_Free(ToriMem_Assets(), pixels);
        return false;
    }
    if( !ProcTexGenerator_Render(gen, program, size, 1.0, pixels, &unsupported, NULL) ||
        unsupported > 0 )
    {
        ProcTexGenerator_Free(gen);
        ToriMem_Free(ToriMem_Assets(), pixels);
        proctex_sprite_put(bc, cache_key, NULL, 0, 0);
        return false;
    }
    ProcTexGenerator_Free(gen);

    proctex_sprite_put(bc, cache_key, pixels, size, size);
    *out_argb = pixels;
    return true;
}

/* Append to a worklist, skipping ids already queued. Returns false when full — bounded so a
 * pathological dependency graph cannot grow the walk without limit. */
static bool
proctex_dep_queue(
    int* list,
    int* count,
    int capacity,
    int value)
{
    if( value < 0 )
        return true;
    for( int i = 0; i < *count; i++ )
        if( list[i] == value )
            return true;
    if( *count >= capacity )
        return false;
    list[(*count)++] = value;
    return true;
}

/*
 * Evaluate one procedural texture into a ToriRS_Texture.
 *
 * Refuses the texture when any operation in its graph has no ported evaluator. That is the
 * whole point of the check: an unported operation contributes flat mid-grey, which would
 * composite into something that looks like a real texture and is not. A missing texture makes
 * the face fall back to flat shading, which is visibly "not textured yet" rather than
 * confidently wrong.
 */
static struct ToriRS_Texture*
proctex_bake(
    const struct RSCache_Dat2ProcTexture* def,
    const struct RSCache_Dat2MaterialTable* materials,
    struct Dat2BuildCache* bc,
    int texture_id,
    int size)
{
    struct ProcTexGenerator* gen;
    struct ToriRS_Texture* texture;
    int32_t* pixels;
    int unsupported = 0;
    bool transparent = false;
    int first_unsupported = -1;

    if( !ProcTexGenerator_IsFullySupported(def, &first_unsupported) )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_PROCTEX_DEBUG") )
            TORIRS_ERR("proctex %d: skipped, operation %d (%s) has no evaluator yet\n",
                texture_id,
                first_unsupported,
                RSCache_ProcTexOpName(first_unsupported));
        return NULL;
    }

    pixels = ToriMem_Calloc(ToriMem_Assets(), (size_t)size * (size_t)size, sizeof(*pixels));
    assert(pixels);

    gen = ProcTexGenerator_New(proctex_resolve_sprite, proctex_resolve_texture, bc);
    if( !gen )
    {
        ToriMem_Free(ToriMem_Assets(), pixels);
        return NULL;
    }

    /* 0.8 matches the gamma the sprite-backed path applies via ToriRS_TextureGammaBlend, so
     * the two systems land at a comparable brightness in the same scene. */
    if( !ProcTexGenerator_Render(gen, def, size, 0.8, pixels, &unsupported, &transparent) ||
        unsupported > 0 )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_PROCTEX_DEBUG") )
            TORIRS_ERR("proctex %d: render failed (unsupported=%d)\n",
                    texture_id, unsupported);
        ProcTexGenerator_Free(gen);
        ToriMem_Free(ToriMem_Assets(), pixels);
        return NULL;
    }
    ProcTexGenerator_Free(gen);

    texture = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*texture));
    assert(texture);
    texture->texels = pixels;
    texture->width = size;
    texture->height = size;
    texture->opaque = !transparent;
    /* Animation and average HSL come from the material when there is one — for rev 555+ the
     * material's animation wins over the texture record's own copy. */
    if( materials && texture_id >= 0 && texture_id < materials->count )
    {
        texture->animation_direction = materials->materials[texture_id].anim_u;
        texture->animation_speed = materials->materials[texture_id].anim_v;
        texture->average_hsl = materials->materials[texture_id].average_hsl;
    }
    else
    {
        texture->animation_direction = def->anim_u;
        texture->animation_speed = def->anim_v;
    }
    if( texture->average_hsl == 0 )
        texture->average_hsl = ToriRS_TextureAverageHsl(pixels, size, size);

    return texture;
}

/* --- one sprite, fetched as a sibling --------------------------------------
 *
 * A procedural program's sprites are known in full before the first read, so
 * each is one sub-task rather than a loop that waits in the middle of itself.
 * That is what keeps the cursors out of the task struct, and the reads still
 * leave in one batch because every sibling queues in the same pass.
 */

struct Task_Dat2TextureSpriteLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int sprite_id;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
Task_Dat2TextureSpriteLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2TextureSpriteLoad* task = (struct Task_Dat2TextureSpriteLoad*)task_base;
    struct RSCache_Dat2DiskArchive const* archive;
    struct RSCache_Dat2SpritePack* pack = NULL;

    PT_BEGIN(&task->pt);

    STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SPRITES, task->sprite_id));
    archive = StoreRead_Dat2(&task->read);
    if( archive )
        pack = RSCache_Dat2SpritePackNewDecodeProfile(
            CacheProvider_Profile(&task->bc->base),
            (const unsigned char*)archive->data,
            archive->data_size,
            RSCACHE_SPRITELOAD_FLAG_NORMALIZE);
    StoreRead_End(&task->read);

    if( pack && pack->count > 0 )
    {
        struct RSCache_Dat2Sprite* sprite = &pack->sprites[0];
        int count = sprite->width * sprite->height;
        int32_t* argb =
            ToriMem_Alloc(ToriMem_Assets(), (size_t)(count > 0 ? count : 1) * sizeof(*argb));

        assert(argb);
        for( int i = 0; i < count; i++ )
            argb[i] = pack->palette[sprite->palette_pixels[i]];
        proctex_sprite_put(task->bc, task->sprite_id, argb, sprite->width, sprite->height);
    }
    else
        /* Record the miss so the resolver fails fast instead of re-searching. */
        proctex_sprite_put(task->bc, task->sprite_id, NULL, 0, 0);
    if( pack )
        RSCache_Dat2SpritePackFree(pack);

    PT_END(&task->pt);
}

static void
Task_Dat2TextureSpriteLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2TextureSpriteLoad_VTable = {
    .step = Task_Dat2TextureSpriteLoad_Step,
    .free = Task_Dat2TextureSpriteLoad_Free,
};

static struct ToriRS_Task*
create_sprite_load(
    struct Dat2BuildCache* bc,
    int sprite_id)
{
    struct Task_Dat2TextureSpriteLoad* task;

    assert(bc);
    if( sprite_id < 0 )
        return NULL;
    /* Already resident in the procedural store: nothing to do, and NULL is
     * what Task_Spawn takes for that. */
    if( proctex_sprite_get(bc, sprite_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2TextureSpriteLoad_VTable;
    strcpy(task->task.name, "Dat2TextureSpriteLoad");
    task->bc = bc;
    task->sprite_id = sprite_id;
    PT_INIT(&task->pt);
    return &task->task;
}

static void
texture_add(
    struct Task_Dat2TextureLoad const* task,
    struct CoopParcel const* part)
{
    struct RSCache_Dat2Texture const* const def = dat2_buildcache_texture_get(task->bc, task->texture_id);
    struct ToriRS_Texture* texture;

    assert(def);
    texture = CoopTextureDecode_Open(part, def);
    if( ToriTelemetry_DebugEnv("TORIRS_TEX_DEBUG") )
        TORIRS_LOG("tex_bake: id=%d layers=%d size=%d opaque=%d hsl=%d\n", task->texture_id, def->sprite_ids_count,
            texture->width, texture->opaque, texture->average_hsl);
    CacheProvider_TextureAdd(&task->bc->base, task->texture_id, texture);
}

static enum ToriRS_TaskStep
Task_Dat2TextureLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2TextureLoad* task = (struct Task_Dat2TextureLoad*)task_base;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    struct RSCache_Dat2Texture const* def;
    struct CoopParcel* part;

    PT_BEGIN(&task->pt);

    /*
     * Decide which texture system this cache uses, once. The materials table existing is the
     * gate (see Dat2BuildCache.proctex_mode), so probe table 26 rather than infer from the
     * revision — a cache can be new enough and still not ship one.
     */
    if( task->bc->proctex_mode == DAT2_PROCTEX_UNPROBED )
    {
        if( RSCache_Dat2UsesProcTextures(CacheProvider_Profile(&task->bc->base), true) )
        {
            STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
                CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MATERIALS, 0));
            archive = StoreRead_Dat2(&task->read);
            /* Another texture's load may have made it meanwhile. */
            if( archive && !task->bc->materials )
            {
                task->bc->materials = RSCache_Dat2MaterialTableNewDecodeProfile(
                    CacheProvider_Profile(&task->bc->base),
                    archive->data,
                    archive->data_size);
            }
            StoreRead_End(&task->read);
            task->bc->proctex_mode =
                task->bc->materials ? DAT2_PROCTEX_PROCEDURAL : DAT2_PROCTEX_SPRITE;
        }
        else
        {
            task->bc->proctex_mode = DAT2_PROCTEX_SPRITE;
        }

        TORIRS_LOG("textures: %s system%s\n",
            task->bc->proctex_mode == DAT2_PROCTEX_PROCEDURAL ? "procedural (RS2 materials)"
                                                              : "sprite-backed",
            task->bc->materials ? "" : " (no materials table)");
    }

    if( task->bc->proctex_mode == DAT2_PROCTEX_PROCEDURAL )
    {
        struct ToriRS_Texture* proc_texture = NULL;

        /* RS2 gives every texture id its own archive, so there is no shared group to memoise
         * — one load per id. */
        STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
            CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_TEXTURES, task->texture_id));
        archive = StoreRead_Dat2(&task->read);
        if( archive )
            task->proc_def = RSCache_Dat2ProcTextureNewDecodeProfile(
                CacheProvider_Profile(&task->bc->base),
                archive->data,
                archive->data_size,
                task->texture_id);
        StoreRead_End(&task->read);

        if( !task->proc_def )
        {
            TORIRS_ERR("Failed to decode proc texture %d\n", task->texture_id);
            PT_EXIT(&task->pt);
        }
        proctex_program_put(task->bc, task->texture_id, task->proc_def);
        /* Owned by the buildcache from here; the local is only a decode handle. */
        task->proc_def = NULL;

        /*
         * Walk the dependency closure before baking. `texture_source` names other programs and
         * `sprite_source` names sprites, and the generator runs synchronously inside a single
         * protothread step — so nothing can be fetched once baking starts. Everything the graph
         * can reach has to be resident first.
         *
         * The worklist grows while being walked (a dependency has dependencies), and residency
         * is what terminates it: an already-decoded program is never re-queued, so a cyclic
         * texture_source reference is naturally bounded.
         */
        proctex_dep_queue(
            task->dep_textures, &task->dep_texture_count, 64, task->texture_id);
        for( task->dep_texture_cursor = 0;
             task->dep_texture_cursor < task->dep_texture_count;
             task->dep_texture_cursor++ )
        {
            struct RSCache_Dat2ProcTexture* dep;

            task->dep_texture_id = task->dep_textures[task->dep_texture_cursor];
            if( !proctex_program_get(task->bc, task->dep_texture_id) )
            {
                STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
                    CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_TEXTURES, task->dep_texture_id));
                archive = StoreRead_Dat2(&task->read);
                dep = NULL;
                if( archive )
                    dep = RSCache_Dat2ProcTextureNewDecodeProfile(
                        CacheProvider_Profile(&task->bc->base),
                        archive->data,
                        archive->data_size,
                        task->dep_texture_id);
                StoreRead_End(&task->read);
                if( !dep )
                    continue;
                proctex_program_put(task->bc, task->dep_texture_id, dep);
            }

            /* Re-read through the cache rather than reusing a pointer from before the await. */
            dep = proctex_program_get(task->bc, task->dep_texture_id);
            if( !dep )
                continue;

            for( int i = 0; i < dep->texture_dependency_count; i++ )
                proctex_dep_queue(
                    task->dep_textures,
                    &task->dep_texture_count,
                    64,
                    dep->texture_dependencies[i]);
            for( int i = 0; i < dep->sprite_dependency_count; i++ )
                proctex_dep_queue(
                    task->dep_sprites,
                    &task->dep_sprite_count,
                    64,
                    dep->sprite_dependencies[i]);
        }

        /* Every dependency, fetched together. The closure above is a real
         * chain -- a program names programs, and each has to be decoded
         * before it can name the next -- but the SPRITES it reaches are a set
         * the moment that walk ends. */
        for( int i = 0; i < task->dep_sprite_count; i++ )
            Task_Spawn(
                &task->task,
                create_sprite_load(task->bc, task->dep_sprites[i]),
                &task->pending);
        TASK_AWAIT_JOIN(&task->task, &task->pt, task->pending);

        proc_texture = proctex_bake(
            proctex_program_get(task->bc, task->texture_id),
            task->bc->materials,
            task->bc,
            task->texture_id,
            PROCTEX_BAKE_SIZE);

        if( !proc_texture )
            PT_EXIT(&task->pt);

        CacheProvider_TextureAdd(&task->bc->base, task->texture_id, proc_texture);
        PT_EXIT(&task->pt);
    }

    /* All texture defs decode on first touch; later tasks skip the archive
     * load entirely instead of re-decompressing it per texture. */
    if( !dat2_buildcache_texture_get(task->bc, task->texture_id) )
    {
        STORE_READ(&task->task, &task->pt, pass, &task->bc->base, &task->read,
            CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_TEXTURES, 0));
        archive = StoreRead_Dat2(&task->read);
        if( archive )
            dat2_buildcache_textures_init_from_archive(task->bc, archive, NULL, 0);
        StoreRead_End(&task->read);
    }

    def = dat2_buildcache_texture_get(task->bc, task->texture_id);
    if( !def )
    {
        TORIRS_ERR("Failed to load dat2 texture %d\n", task->texture_id);
        PT_EXIT(&task->pt);
    }

    if( def->sprite_ids_count <= 0 || def->sprite_ids_count > COOP_TEXTURE_LAYERS_MAX )
    {
        TORIRS_LOG("Dat2 texture %d has %d sprite layers\n", task->texture_id, def->sprite_ids_count);
        PT_EXIT(&task->pt);
    }

    /* 128, or 64 under [memory] lowmem=1 (the reference's low-memory mode; a
     * 128 sprite is sampled down). */
    CoopJob_StartNow(task->bc->base.coop, &task->task, &task->job, COOP_KIND_TEXTURE_DECODE,
        (uint64_t)task->texture_id + 1u,
        CoopTextureDecode_In(
            CacheProvider_Profile(&task->bc->base), def, task->bc->base.texture_size_max == 64 ? 64 : 128));
    COOP_AWAIT_PART(&task->pt, &task->job);
    part = CoopJob_TakePart(&task->job);
    if( part && !CacheProvider_TextureHas(&task->bc->base, task->texture_id) )
        texture_add(task, part);
    CoopParcel_Free(part);
    if( !part )
        TORIRS_ERR("Failed to bake dat2 texture %d\n", task->texture_id);

    PT_END(&task->pt);
}

static void
Task_Dat2TextureLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2TextureLoad* task = (struct Task_Dat2TextureLoad*)task_base;
    StoreRead_End(&task->read);
    CoopJob_End(&task->job);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2TextureLoad_VTable = {
    .step = Task_Dat2TextureLoad_Step,
    .free = Task_Dat2TextureLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2TextureLoad(
    struct CacheProvider* provider,
    int texture_id)
{
    struct Dat2BuildCache* dat2_buildcache;
    struct Task_Dat2TextureLoad* task;

    assert(provider);

    dat2_buildcache = (struct Dat2BuildCache*)provider;
    if( CacheProvider_TextureHas(provider, texture_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2TextureLoad_VTable;
    strcpy(task->task.name, "Dat2TextureLoad");
    task->bc = dat2_buildcache;
    task->texture_id = texture_id;
    PT_INIT(&task->pt);
    return &task->task;
}
