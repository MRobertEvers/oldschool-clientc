#include "mem/torirs_mem.h"
#include "mem/torimem_rscache.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_music.h"

#include "engine/dat1/dat1_tasks.h"
#include "engine/task_model_load.h"
#include "engine/torirs_sprite_from_rscache.h"
#include "engine/torirs_types.h"
#include "ui/ifstore.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct MapEntry_CacheModel
{
    int id;
    struct RSCache_Model* model;
};

struct MapEntry_Terrain
{
    int id;
    struct RSCache_MapTerrain* terrain;
};

struct MapEntry_Scenery
{
    int id;
    struct RSCache_MapLocs* locs;
};

struct MapEntry_ConfigObj
{
    int id;
    struct RSCache_Dat1ConfigObj* obj;
};

struct MapEntry_ConfigNpc
{
    int id;
    struct RSCache_Dat1ConfigNpc* npc;
};

struct MapEntry_ConfigIdk
{
    int id;
    struct RSCache_Dat1ConfigIdk* idk;
};

struct MapEntry_AnimBaseFrames
{
    int id;
    struct RSCache_Dat1AnimBaseFrames* animbaseframes;
};

#define DAT1_MODEL_MAP_CAPACITY 8192
#define DAT1_MAP_REGION_CAPACITY 512
#define DAT1_CONFIG_MAP_CAPACITY 4096

static size_t
dat1_hmap_buffer_bytes(
    size_t entry_size,
    size_t capacity)
{
    const size_t align = 16;
    size_t entry_offset = align;
    size_t raw_stride = entry_offset + entry_size;
    size_t stride = (raw_stride + align - 1) & ~(align - 1);
    return align + stride * capacity;
}

static struct HMap*
dat1_hmap_new(
    size_t entry_size,
    size_t capacity)
{
    size_t buffer_size = dat1_hmap_buffer_bytes(entry_size, capacity);
    void* buffer = ToriMem_Alloc(ToriMem_Assets(), buffer_size);
    assert(buffer);

    struct HashConfig config = {
        .key_size = sizeof(int),
        .entry_size = entry_size,
        .buffer = buffer,
        .buffer_size = buffer_size,
        .capacity = capacity,
    };
    struct HMap* map = hmap_new(&config, 0);
    assert(map);
    return map;
}

static void
dat1_hmap_free(struct HMap* map)
{
    if( !map )
        return;
    ToriMem_Free(ToriMem_Assets(), hmap_free(map));
}

static void
dat1_hmap_maybe_grow(struct HMap** map_out)
{
    struct HMap* map;
    size_t new_capacity;
    size_t buffer_size;
    void* new_buffer;
    void* old_buffer;

    assert(map_out);
    map = *map_out;
    assert(map);

    if( map->size * 4 <= map->capacity * 3 )
        return;

    new_capacity = map->capacity * 2;
    buffer_size = dat1_hmap_buffer_bytes(map->entry_size, new_capacity);
    new_buffer = ToriMem_Alloc(ToriMem_Assets(), buffer_size);
    assert(new_buffer);

    if( hmap_resize(*map_out, new_buffer, buffer_size, new_capacity, &old_buffer) != HMAP_OK )
    {
        ToriMem_Free(ToriMem_Assets(), new_buffer);
        return;
    }

    ToriMem_Free(ToriMem_Assets(), old_buffer);
}

static void
dat1_hmap_prepare_insert(struct HMap** map_out)
{
    assert(map_out);
    assert(*map_out);
    if( (*map_out)->capacity > 0 && (*map_out)->size * 4 >= (*map_out)->capacity * 3 )
        dat1_hmap_maybe_grow(map_out);
}

static void
dat1_jagfile_set(
    struct RSCache_FileListDat** slot,
    struct RSCache_FileListDat* jagfile)
{
    assert(slot);
    if( *slot )
        RSCache_FileListDatFree(*slot);
    *slot = jagfile;
}

static void
dat1_jagfile_clear(struct RSCache_FileListDat** slot)
{
    assert(slot);
    if( *slot )
        RSCache_FileListDatFree(*slot);
    *slot = NULL;
}

/*
 * CacheProviderVTable::ModelUseFlags: the version list's "model_index", one
 * byte per model (OnDemand.modelUse; LostCity's packer names the bits). Read
 * once from the resident version list, kept with it. NULL before a version
 * list is resident, or on a cache that has none (225 loads its models from a
 * jagfile and has no on-demand index).
 */
static uint8_t const*
Dat1_ModelUseFlags(
    struct CacheProvider* provider,
    int* out_count)
{
    struct Dat1BuildCache* bc = (struct Dat1BuildCache*)provider;
    struct RSCache_FileListDat* versionlist;
    int data_idx;

    assert(provider);
    assert(out_count);
    *out_count = 0;
    if( !bc->model_use )
    {
        versionlist = bc->versionlist_jagfile;
        if( !versionlist )
            return NULL;
        data_idx = RSCache_FileListDatFindFileByName(versionlist, "model_index");
        if( data_idx < 0 || versionlist->file_sizes[data_idx] <= 0 )
            return NULL;
        bc->model_use_count = versionlist->file_sizes[data_idx];
        bc->model_use = ToriMem_Alloc(ToriMem_Assets(), (size_t)bc->model_use_count);
        assert(bc->model_use);
        memcpy(bc->model_use, versionlist->files[data_idx], (size_t)bc->model_use_count);
    }
    *out_count = bc->model_use_count;
    return bc->model_use;
}

static struct CacheProviderVTable dat1_vtable = {
    .Task_ModelLoad = CreateTask_SealedModelLoad,
    .ModelUseFlags = Dat1_ModelUseFlags,
    .Task_ComponentPackLoad = CreateTask_Dat1ComponentPackLoad,
    .Task_ClientScriptLoad = CreateTask_Dat1ClientScriptLoad,
    .ComponentPackDecode = Dat1_ComponentPackDecodeResident,
    .Task_ObjLoad = CreateTask_Dat1ObjLoad,
    .Task_NpcLoad = CreateTask_Dat1NpcLoad,
    .Task_SpotanimLoad = CreateTask_Dat1SpotanimLoad,
    .Task_IdkLoad = CreateTask_Dat1IdkLoad,
    .Task_IdkTableLoad = CreateTask_Dat1IdkTableLoad,
    .Task_MapTerrainLoad = CreateTask_Dat1MapTerrainLoad,
    .Task_MapSceneryLoad = CreateTask_Dat1MapSceneryLoad,
    .Task_LocLoad = CreateTask_Dat1LocLoad,
    .Task_FlotypeLoad = CreateTask_Dat1FlotypeLoad,
    .Task_UnderlayLoad = CreateTask_Dat1UnderlayLoad,
    .Task_TextureLoad = CreateTask_Dat1TextureLoad,
    .Task_SequenceLoad = CreateTask_Dat1SequenceLoad,
    .Task_SpriteLoad = CreateTask_Dat1SpriteLoad,
    .Task_SpriteLoadByName = CreateTask_Dat1SpriteLoadByName,
    .Task_SpriteLoadFromSource = CreateTask_Dat1SpriteLoadFromSource,
    .Task_FontLoad = CreateTask_Dat1FontLoad,
    .Task_FontLoadByName = CreateTask_Dat1FontLoadByName,
    .Task_EnumLoad = NULL,
    .Task_StructLoad = NULL,
    .Task_ComponentLoad = CreateTask_Dat1ComponentLoad,
};

struct Dat1BuildCache*
dat1_buildcache_new(void)
{
    struct Dat1BuildCache* dat1_buildcache =
        ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*dat1_buildcache));
    assert(dat1_buildcache);

    dat1_buildcache->next_sprite_id = DAT1_SPRITE_ID_BASE;
    dat1_buildcache->base.vtable = &dat1_vtable;
    CacheProvider_InitEngineCaches(&dat1_buildcache->base);
    dat1_buildcache->models_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_CacheModel), DAT1_MODEL_MAP_CAPACITY);
    dat1_buildcache->obj_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_ConfigObj), DAT1_CONFIG_MAP_CAPACITY);
    dat1_buildcache->npc_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_ConfigNpc), DAT1_CONFIG_MAP_CAPACITY);
    dat1_buildcache->idk_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_ConfigIdk), DAT1_CONFIG_MAP_CAPACITY);
    dat1_buildcache->map_terrain_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_Terrain), DAT1_MAP_REGION_CAPACITY);
    dat1_buildcache->map_scenery_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_Scenery), DAT1_MAP_REGION_CAPACITY);
    dat1_buildcache->animbaseframes_hmap =
        dat1_hmap_new(sizeof(struct MapEntry_AnimBaseFrames), DAT1_CONFIG_MAP_CAPACITY);

    return dat1_buildcache;
}

static void
dat1_hmap_reset(
    struct HMap** map_out,
    size_t entry_size,
    size_t capacity)
{
    assert(map_out);
    dat1_hmap_free(*map_out);
    *map_out = dat1_hmap_new(entry_size, capacity);
}

void
dat1_buildcache_free(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);

    dat1_jagfile_clear(&dat1_buildcache->config_jagfile);
    dat1_jagfile_clear(&dat1_buildcache->versionlist_jagfile);
    ToriMem_Free(ToriMem_Assets(), dat1_buildcache->anim_versions);
    dat1_buildcache->anim_versions = NULL;
    ToriMem_Free(ToriMem_Assets(), dat1_buildcache->model_use);
    dat1_buildcache->model_use = NULL;
    dat1_buildcache->model_use_count = 0;
    ToriMem_Free(ToriMem_Assets(), dat1_buildcache->anim_frame_dir);
    dat1_buildcache->anim_frame_dir = NULL;
    dat1_jagfile_clear(&dat1_buildcache->media_2d_graphics_jagfile);
    dat1_jagfile_clear(&dat1_buildcache->title_fonts_jagfile);
    dat1_jagfile_clear(&dat1_buildcache->textures_jagfile);
    if( dat1_buildcache->loc_index )
    {
        RSCache_FileListDatIndexedFree(dat1_buildcache->loc_index);
        dat1_buildcache->loc_index = NULL;
    }
    IfStore_Free(dat1_buildcache->interfaces_store);
    dat1_buildcache->interfaces_store = NULL;
    Dat1_MusicFree(dat1_buildcache->music);
    dat1_buildcache->music = NULL;

    dat1_buildcache_models_cleanup(dat1_buildcache);
    dat1_buildcache_objs_cleanup(dat1_buildcache);
    dat1_buildcache_npcs_cleanup(dat1_buildcache);
    dat1_buildcache_idks_cleanup(dat1_buildcache);
    dat1_buildcache_map_terrain_cleanup(dat1_buildcache);
    dat1_buildcache_map_scenery_cleanup(dat1_buildcache);
    dat1_buildcache_animbaseframes_cleanup(dat1_buildcache);
    if( dat1_buildcache->seq_list )
    {
        RSCache_Dat1ConfigSeqListFree(dat1_buildcache->seq_list);
        dat1_buildcache->seq_list = NULL;
    }
    if( dat1_buildcache->spotanim_list )
    {
        RSCache_Dat1ConfigSpotanimListFree(dat1_buildcache->spotanim_list);
        dat1_buildcache->spotanim_list = NULL;
    }
    if( dat1_buildcache->sound_bank )
    {
        RSCache_SoundBankFree(dat1_buildcache->sound_bank);
        dat1_buildcache->sound_bank = NULL;
    }
    dat1_jagfile_set(&dat1_buildcache->sounds_jagfile, NULL);

    dat1_hmap_free(dat1_buildcache->animbaseframes_hmap);
    dat1_hmap_free(dat1_buildcache->models_hmap);
    dat1_hmap_free(dat1_buildcache->obj_hmap);
    dat1_hmap_free(dat1_buildcache->npc_hmap);
    dat1_hmap_free(dat1_buildcache->idk_hmap);
    dat1_hmap_free(dat1_buildcache->map_terrain_hmap);
    dat1_hmap_free(dat1_buildcache->map_scenery_hmap);
    CacheProvider_FreeEngineCaches(&dat1_buildcache->base);

    ToriMem_Free(ToriMem_Assets(), dat1_buildcache);
}

struct CacheProvider*
dat1_buildcache_as_provider(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return &dat1_buildcache->base;
}

void
dat1_buildcache_set_config_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* config_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->config_jagfile, config_jagfile);
}

void
dat1_buildcache_clear_config_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    dat1_jagfile_clear(&dat1_buildcache->config_jagfile);
}

struct RSCache_FileListDat*
dat1_buildcache_get_config_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->config_jagfile;
}

void
dat1_buildcache_set_versionlist_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* versionlist_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->versionlist_jagfile, versionlist_jagfile);
}

void
dat1_buildcache_clear_versionlist_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    dat1_jagfile_clear(&dat1_buildcache->versionlist_jagfile);
}

struct RSCache_FileListDat*
dat1_buildcache_get_versionlist_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->versionlist_jagfile;
}

void
dat1_buildcache_set_textures_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* textures_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->textures_jagfile, textures_jagfile);
}

struct RSCache_FileListDat*
dat1_buildcache_get_textures_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->textures_jagfile;
}

void
dat1_buildcache_set_sounds_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* sounds_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->sounds_jagfile, sounds_jagfile);
}

struct RSCache_SoundBank*
dat1_buildcache_get_sound_bank(struct Dat1BuildCache* dat1_buildcache)
{
    int sounds_idx;

    assert(dat1_buildcache);
    if( dat1_buildcache->sound_bank )
        return dat1_buildcache->sound_bank;
    if( !dat1_buildcache->sounds_jagfile )
        return NULL;

    sounds_idx =
        RSCache_FileListDatFindFileByName(dat1_buildcache->sounds_jagfile, "sounds.dat");
    if( sounds_idx < 0 )
        return NULL;

    dat1_buildcache->sound_bank = RSCache_SoundBankNewDecode(
        CacheProvider_Profile(&dat1_buildcache->base),
        dat1_buildcache->sounds_jagfile->files[sounds_idx],
        dat1_buildcache->sounds_jagfile->file_sizes[sounds_idx]);
    if( !dat1_buildcache->sound_bank )
    {
        TORIRS_LOG("dat1 sound: sounds.dat did not decode\n");
        return NULL;
    }
    /* The stream is self-terminating, so a short read means a mis-framed record
     * and every effect after it is suspect. Worth saying out loud — the sounds
     * would still play, just the wrong ones. */
    if( dat1_buildcache->sound_bank->_consumed !=
        dat1_buildcache->sounds_jagfile->file_sizes[sounds_idx] )
        TORIRS_LOG("dat1 sound: sounds.dat consumed %d of %d bytes\n",
            dat1_buildcache->sound_bank->_consumed,
            dat1_buildcache->sounds_jagfile->file_sizes[sounds_idx]);
    return dat1_buildcache->sound_bank;
}

struct RSCache_FileListDatIndexed*
dat1_buildcache_get_loc_index(struct Dat1BuildCache* dat1_buildcache)
{
    struct RSCache_FileListDat* config_jagfile;
    int data_idx;
    int index_idx;

    assert(dat1_buildcache);
    if( dat1_buildcache->loc_index )
        return dat1_buildcache->loc_index;

    config_jagfile = dat1_buildcache->config_jagfile;
    if( !config_jagfile )
        return NULL;

    data_idx = RSCache_FileListDatFindFileByName(config_jagfile, "loc.dat");
    index_idx = RSCache_FileListDatFindFileByName(config_jagfile, "loc.idx");
    if( data_idx < 0 || index_idx < 0 )
        return NULL;

    dat1_buildcache->loc_index = RSCache_FileListDatIndexedNewFromDecode(
        config_jagfile->files[index_idx],
        config_jagfile->file_sizes[index_idx],
        config_jagfile->files[data_idx],
        config_jagfile->file_sizes[data_idx]);
    return dat1_buildcache->loc_index;
}

struct RSCache_Dat1ConfigSeqList*
dat1_buildcache_get_seq_list(struct Dat1BuildCache* dat1_buildcache)
{
    struct RSCache_FileListDat* config_jagfile;
    int data_idx;

    assert(dat1_buildcache);
    if( dat1_buildcache->seq_list )
        return dat1_buildcache->seq_list;

    config_jagfile = dat1_buildcache->config_jagfile;
    if( !config_jagfile )
        return NULL;

    data_idx = RSCache_FileListDatFindFileByName(config_jagfile, "seq.dat");
    if( data_idx < 0 )
        return NULL;

    dat1_buildcache->seq_list = RSCache_Dat1ConfigSeqListNewDecode(
        config_jagfile->files[data_idx], config_jagfile->file_sizes[data_idx]);
    return dat1_buildcache->seq_list;
}

struct RSCache_Dat1ConfigSpotanimList*
dat1_buildcache_get_spotanim_list(struct Dat1BuildCache* dat1_buildcache)
{
    struct RSCache_FileListDat* config_jagfile;
    int data_idx;

    assert(dat1_buildcache);
    if( dat1_buildcache->spotanim_list )
        return dat1_buildcache->spotanim_list;

    config_jagfile = dat1_buildcache->config_jagfile;
    if( !config_jagfile )
        return NULL;

    data_idx = RSCache_FileListDatFindFileByName(config_jagfile, "spotanim.dat");
    if( data_idx < 0 )
        return NULL;

    dat1_buildcache->spotanim_list = RSCache_Dat1ConfigSpotanimListNewDecode(
        config_jagfile->files[data_idx], config_jagfile->file_sizes[data_idx]);
    return dat1_buildcache->spotanim_list;
}

uint16_t const*
dat1_buildcache_get_anim_versions(
    struct Dat1BuildCache* dat1_buildcache,
    int* out_count)
{
    struct RSCache_FileListDat* versionlist;
    int data_idx;
    int count;
    unsigned char const* data;

    assert(dat1_buildcache);
    if( out_count )
        *out_count = dat1_buildcache->anim_version_count;
    if( dat1_buildcache->anim_versions )
        return dat1_buildcache->anim_versions;

    versionlist = dat1_buildcache->versionlist_jagfile;
    if( !versionlist )
        return NULL;

    data_idx = RSCache_FileListDatFindFileByName(versionlist, "anim_version");
    if( data_idx < 0 )
        return NULL;

    data = (unsigned char const*)versionlist->files[data_idx];
    count = versionlist->file_sizes[data_idx] / 2;
    dat1_buildcache->anim_versions =
        ToriMem_Alloc(ToriMem_Assets(), (size_t)count * sizeof(uint16_t));
    assert(dat1_buildcache->anim_versions);
    for( int i = 0; i < count; i++ )
        dat1_buildcache->anim_versions[i] =
            (uint16_t)((data[i * 2] << 8) | data[(i * 2) + 1]);
    dat1_buildcache->anim_version_count = count;
    if( out_count )
        *out_count = count;
    return dat1_buildcache->anim_versions;
}

struct RSCache_Dat1AnimFrame const*
dat1_buildcache_anim_frame_get(
    struct Dat1BuildCache* dat1_buildcache,
    int frame_id)
{
    assert(dat1_buildcache);
    if( frame_id < 0 || frame_id >= dat1_buildcache->anim_frame_dir_cap )
        return NULL;
    return dat1_buildcache->anim_frame_dir[frame_id];
}

/* Register an archive's frames into the global id directory (grow-on-max). */
static void
dat1_anim_frame_dir_add(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_Dat1AnimBaseFrames const* abf)
{
    int max_id = -1;
    for( int i = 0; i < abf->frame_count; i++ )
        if( abf->frames[i].id > max_id )
            max_id = abf->frames[i].id;
    if( max_id < 0 )
        return;
    if( max_id >= dat1_buildcache->anim_frame_dir_cap )
    {
        int cap = dat1_buildcache->anim_frame_dir_cap ? dat1_buildcache->anim_frame_dir_cap : 1024;
        while( cap <= max_id )
            cap *= 2;
        dat1_buildcache->anim_frame_dir = ToriMem_Realloc(
            ToriMem_Assets(),
            dat1_buildcache->anim_frame_dir,
            (size_t)cap * sizeof(*dat1_buildcache->anim_frame_dir));
        assert(dat1_buildcache->anim_frame_dir);
        memset(
            dat1_buildcache->anim_frame_dir + dat1_buildcache->anim_frame_dir_cap,
            0,
            (size_t)(cap - dat1_buildcache->anim_frame_dir_cap) *
                sizeof(*dat1_buildcache->anim_frame_dir));
        dat1_buildcache->anim_frame_dir_cap = cap;
    }
    for( int i = 0; i < abf->frame_count; i++ )
        dat1_buildcache->anim_frame_dir[abf->frames[i].id] = &abf->frames[i];
}

void
dat1_buildcache_animbaseframes_add(
    struct Dat1BuildCache* dat1_buildcache,
    int animbaseframes_id,
    struct RSCache_Dat1AnimBaseFrames* animbaseframes)
{
    struct MapEntry_AnimBaseFrames* entry;

    assert(dat1_buildcache);
    assert(animbaseframes);

    dat1_hmap_prepare_insert(&dat1_buildcache->animbaseframes_hmap);
    entry = (struct MapEntry_AnimBaseFrames*)hmap_search(
        dat1_buildcache->animbaseframes_hmap, &animbaseframes_id, HMAP_INSERT);
    assert(entry && "AnimBaseFrames must be inserted into hmap");

    if( entry->animbaseframes )
        RSCache_Dat1AnimBaseFramesFree(entry->animbaseframes);
    entry->id = animbaseframes_id;
    entry->animbaseframes = animbaseframes;

    /* Frames are addressed globally by id (seq.dat references them that
     * way); register this archive's frames in the directory. */
    dat1_anim_frame_dir_add(dat1_buildcache, animbaseframes);
}

struct RSCache_Dat1AnimBaseFrames*
dat1_buildcache_animbaseframes_get(
    struct Dat1BuildCache* dat1_buildcache,
    int animbaseframes_id)
{
    struct MapEntry_AnimBaseFrames* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_AnimBaseFrames*)hmap_search(
        dat1_buildcache->animbaseframes_hmap, &animbaseframes_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->animbaseframes;
}

void
dat1_buildcache_animbaseframes_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_AnimBaseFrames* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->animbaseframes_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->animbaseframes_hmap);
    while( (entry = (struct MapEntry_AnimBaseFrames*)hmap_iter_next(iter)) )
    {
        if( entry->animbaseframes )
            RSCache_Dat1AnimBaseFramesFree(entry->animbaseframes);
        entry->animbaseframes = NULL;
    }
    hmap_iter_free(iter);
    dat1_hmap_reset(
        &dat1_buildcache->animbaseframes_hmap,
        sizeof(struct MapEntry_AnimBaseFrames),
        DAT1_CONFIG_MAP_CAPACITY);
}

void
dat1_buildcache_set_media_2d_graphics_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* media_2d_graphics_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->media_2d_graphics_jagfile, media_2d_graphics_jagfile);
}

void
dat1_buildcache_clear_media_2d_graphics_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    dat1_jagfile_clear(&dat1_buildcache->media_2d_graphics_jagfile);
}

struct RSCache_FileListDat*
dat1_buildcache_get_media_2d_graphics_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->media_2d_graphics_jagfile;
}

void
dat1_buildcache_set_title_fonts_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    struct RSCache_FileListDat* title_fonts_jagfile)
{
    assert(dat1_buildcache);
    dat1_jagfile_set(&dat1_buildcache->title_fonts_jagfile, title_fonts_jagfile);
}

void
dat1_buildcache_clear_title_fonts_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    dat1_jagfile_clear(&dat1_buildcache->title_fonts_jagfile);
}

struct RSCache_FileListDat*
dat1_buildcache_get_title_fonts_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->title_fonts_jagfile;
}

void
dat1_buildcache_model_add(
    struct Dat1BuildCache* dat1_buildcache,
    int model_id,
    struct RSCache_Model* model)
{
    struct MapEntry_CacheModel* entry;

    assert(dat1_buildcache);
    assert(model);

    dat1_hmap_prepare_insert(&dat1_buildcache->models_hmap);
    entry = (struct MapEntry_CacheModel*)hmap_search(
        dat1_buildcache->models_hmap, &model_id, HMAP_INSERT);
    assert(entry && "Model must be inserted into hmap");

    entry->id = model_id;
    entry->model = model;
}

struct RSCache_Model*
dat1_buildcache_model_get(
    struct Dat1BuildCache* dat1_buildcache,
    int model_id)
{
    struct MapEntry_CacheModel* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_CacheModel*)hmap_search(
        dat1_buildcache->models_hmap, &model_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->model;
}

void
dat1_buildcache_model_remove(
    struct Dat1BuildCache* dat1_buildcache,
    int model_id)
{
    struct MapEntry_CacheModel* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_CacheModel*)hmap_search(
        dat1_buildcache->models_hmap, &model_id, HMAP_REMOVE);
    if( !entry || !entry->model )
        return;

    RSCache_ModelFree(entry->model);
    entry->model = NULL;
}

void
dat1_buildcache_models_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_CacheModel* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->models_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->models_hmap);
    while( (entry = (struct MapEntry_CacheModel*)hmap_iter_next(iter)) )
    {
        if( entry->model )
            RSCache_ModelFree(entry->model);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->models_hmap,
        sizeof(struct MapEntry_CacheModel),
        DAT1_MODEL_MAP_CAPACITY);
}

void
dat1_buildcache_map_terrain_add(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id,
    struct RSCache_MapTerrain* terrain)
{
    struct MapEntry_Terrain* entry;

    assert(dat1_buildcache);
    assert(terrain);

    dat1_hmap_prepare_insert(&dat1_buildcache->map_terrain_hmap);
    entry = (struct MapEntry_Terrain*)hmap_search(
        dat1_buildcache->map_terrain_hmap, &map_id, HMAP_INSERT);
    assert(entry && "Terrain must be inserted into hmap");

    entry->id = map_id;
    entry->terrain = terrain;
}

struct RSCache_MapTerrain*
dat1_buildcache_map_terrain_get(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id)
{
    struct MapEntry_Terrain* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_Terrain*)hmap_search(
        dat1_buildcache->map_terrain_hmap, &map_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->terrain;
}

bool
dat1_buildcache_map_terrain_has(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id)
{
    return dat1_buildcache_map_terrain_get(dat1_buildcache, map_id) != NULL;
}

void
dat1_buildcache_map_terrain_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_Terrain* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->map_terrain_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->map_terrain_hmap);
    while( (entry = (struct MapEntry_Terrain*)hmap_iter_next(iter)) )
    {
        if( entry->terrain )
            RSCache_MapTerrainFree(entry->terrain);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->map_terrain_hmap,
        sizeof(struct MapEntry_Terrain),
        DAT1_MAP_REGION_CAPACITY);
}

void
dat1_buildcache_map_scenery_add(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id,
    struct RSCache_MapLocs* locs)
{
    struct MapEntry_Scenery* entry;

    assert(dat1_buildcache);
    assert(locs);

    dat1_hmap_prepare_insert(&dat1_buildcache->map_scenery_hmap);
    entry = (struct MapEntry_Scenery*)hmap_search(
        dat1_buildcache->map_scenery_hmap, &map_id, HMAP_INSERT);
    assert(entry && "Scenery must be inserted into hmap");

    entry->id = map_id;
    entry->locs = locs;
}

struct RSCache_MapLocs*
dat1_buildcache_map_scenery_get(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id)
{
    struct MapEntry_Scenery* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_Scenery*)hmap_search(
        dat1_buildcache->map_scenery_hmap, &map_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->locs;
}

bool
dat1_buildcache_map_scenery_has(
    struct Dat1BuildCache* dat1_buildcache,
    int map_id)
{
    return dat1_buildcache_map_scenery_get(dat1_buildcache, map_id) != NULL;
}

void
dat1_buildcache_map_scenery_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_Scenery* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->map_scenery_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->map_scenery_hmap);
    while( (entry = (struct MapEntry_Scenery*)hmap_iter_next(iter)) )
    {
        if( entry->locs )
            RSCache_MapLocsFree(entry->locs);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->map_scenery_hmap,
        sizeof(struct MapEntry_Scenery),
        DAT1_MAP_REGION_CAPACITY);
}

void
dat1_buildcache_prune(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);

    dat1_buildcache_models_cleanup(dat1_buildcache);
    dat1_buildcache_objs_cleanup(dat1_buildcache);
    dat1_buildcache_npcs_cleanup(dat1_buildcache);
    dat1_buildcache_idks_cleanup(dat1_buildcache);
    dat1_buildcache_map_terrain_cleanup(dat1_buildcache);
    dat1_buildcache_map_scenery_cleanup(dat1_buildcache);
}

void
dat1_buildcache_obj_add(
    struct Dat1BuildCache* dat1_buildcache,
    int obj_id,
    struct RSCache_Dat1ConfigObj* obj)
{
    struct MapEntry_ConfigObj* entry;

    assert(dat1_buildcache);
    assert(obj);

    dat1_hmap_prepare_insert(&dat1_buildcache->obj_hmap);
    entry = (struct MapEntry_ConfigObj*)hmap_search(
        dat1_buildcache->obj_hmap, &obj_id, HMAP_INSERT);
    assert(entry && "Obj must be inserted into hmap");

    if( entry->obj )
        RSCache_Dat1ConfigObjFree(entry->obj);

    entry->id = obj_id;
    entry->obj = obj;
}

struct RSCache_Dat1ConfigObj*
dat1_buildcache_obj_get(
    struct Dat1BuildCache* dat1_buildcache,
    int obj_id)
{
    struct MapEntry_ConfigObj* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_ConfigObj*)hmap_search(
        dat1_buildcache->obj_hmap, &obj_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->obj;
}

bool
dat1_buildcache_obj_has(
    struct Dat1BuildCache* dat1_buildcache,
    int obj_id)
{
    return dat1_buildcache_obj_get(dat1_buildcache, obj_id) != NULL;
}

void
dat1_buildcache_objs_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_ConfigObj* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->obj_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->obj_hmap);
    while( (entry = (struct MapEntry_ConfigObj*)hmap_iter_next(iter)) )
    {
        if( entry->obj )
            RSCache_Dat1ConfigObjFree(entry->obj);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->obj_hmap, sizeof(struct MapEntry_ConfigObj), DAT1_CONFIG_MAP_CAPACITY);
}

struct RSCache_Dat1ConfigObj*
dat1_buildcache_obj_load_from_config_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    int obj_id)
{
    struct RSCache_FileListDat* config_jagfile;
    struct RSCache_Dat1ConfigObj* existing;
    struct RSCache_FileListDatIndexed* filelist_indexed;
    struct RSCache_Dat1ConfigObj* obj;
    int data_file_idx;
    int index_file_idx;

    assert(dat1_buildcache);

    if( obj_id < 0 )
        return NULL;

    existing = dat1_buildcache_obj_get(dat1_buildcache, obj_id);
    if( existing )
        return existing;

    config_jagfile = dat1_buildcache->config_jagfile;
    if( !config_jagfile )
        return NULL;

    data_file_idx = RSCache_FileListDatFindFileByName(config_jagfile, "obj.dat");
    index_file_idx = RSCache_FileListDatFindFileByName(config_jagfile, "obj.idx");
    if( data_file_idx == -1 || index_file_idx == -1 )
        return NULL;

    filelist_indexed = RSCache_FileListDatIndexedNewFromDecode(
        config_jagfile->files[index_file_idx],
        config_jagfile->file_sizes[index_file_idx],
        config_jagfile->files[data_file_idx],
        config_jagfile->file_sizes[data_file_idx]);
    if( !filelist_indexed || obj_id >= filelist_indexed->offset_count )
    {
        RSCache_FileListDatIndexedFree(filelist_indexed);
        return NULL;
    }

    obj = RSCache_Dat1ConfigObjDecodeOne(
        filelist_indexed->data + filelist_indexed->offsets[obj_id],
        filelist_indexed->data_size - filelist_indexed->offsets[obj_id]);
    if( obj )
        dat1_buildcache_obj_add(dat1_buildcache, obj_id, obj);

    RSCache_FileListDatIndexedFree(filelist_indexed);
    return obj;
}

void
dat1_buildcache_npc_add(
    struct Dat1BuildCache* dat1_buildcache,
    int npc_id,
    struct RSCache_Dat1ConfigNpc* npc)
{
    struct MapEntry_ConfigNpc* entry;

    assert(dat1_buildcache);
    assert(npc);

    dat1_hmap_prepare_insert(&dat1_buildcache->npc_hmap);
    entry = (struct MapEntry_ConfigNpc*)hmap_search(
        dat1_buildcache->npc_hmap, &npc_id, HMAP_INSERT);
    assert(entry && "Npc must be inserted into hmap");

    if( entry->npc )
        RSCache_Dat1ConfigNpcFree(entry->npc);

    entry->id = npc_id;
    entry->npc = npc;
}

struct RSCache_Dat1ConfigNpc*
dat1_buildcache_npc_get(
    struct Dat1BuildCache* dat1_buildcache,
    int npc_id)
{
    struct MapEntry_ConfigNpc* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_ConfigNpc*)hmap_search(
        dat1_buildcache->npc_hmap, &npc_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->npc;
}

bool
dat1_buildcache_npc_has(
    struct Dat1BuildCache* dat1_buildcache,
    int npc_id)
{
    return dat1_buildcache_npc_get(dat1_buildcache, npc_id) != NULL;
}

void
dat1_buildcache_npcs_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_ConfigNpc* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->npc_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->npc_hmap);
    while( (entry = (struct MapEntry_ConfigNpc*)hmap_iter_next(iter)) )
    {
        if( entry->npc )
            RSCache_Dat1ConfigNpcFree(entry->npc);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->npc_hmap, sizeof(struct MapEntry_ConfigNpc), DAT1_CONFIG_MAP_CAPACITY);
}

struct RSCache_Dat1ConfigNpc*
dat1_buildcache_npc_load_from_config_jagfile(
    struct Dat1BuildCache* dat1_buildcache,
    int npc_id)
{
    struct RSCache_FileListDat* config_jagfile;
    struct RSCache_Dat1ConfigNpc* existing;
    struct RSCache_FileListDatIndexed* filelist_indexed;
    struct RSCache_Buffer buffer;
    struct RSCache_Dat1ConfigNpc* npc;
    int data_file_idx;
    int index_file_idx;

    assert(dat1_buildcache);

    if( npc_id < 0 )
        return NULL;

    existing = dat1_buildcache_npc_get(dat1_buildcache, npc_id);
    if( existing )
        return existing;

    config_jagfile = dat1_buildcache->config_jagfile;
    if( !config_jagfile )
        return NULL;

    data_file_idx = RSCache_FileListDatFindFileByName(config_jagfile, "npc.dat");
    index_file_idx = RSCache_FileListDatFindFileByName(config_jagfile, "npc.idx");
    if( data_file_idx == -1 || index_file_idx == -1 )
        return NULL;

    filelist_indexed = RSCache_FileListDatIndexedNewFromDecode(
        config_jagfile->files[index_file_idx],
        config_jagfile->file_sizes[index_file_idx],
        config_jagfile->files[data_file_idx],
        config_jagfile->file_sizes[data_file_idx]);
    if( !filelist_indexed || npc_id >= filelist_indexed->offset_count )
    {
        RSCache_FileListDatIndexedFree(filelist_indexed);
        return NULL;
    }

    RSCache_BufferInit(
        &buffer,
        (uint8_t*)(filelist_indexed->data + filelist_indexed->offsets[npc_id]),
        (uint32_t)(filelist_indexed->data_size - filelist_indexed->offsets[npc_id]));

    npc = RSCache_Dat1ConfigNpcDecodeOne(&buffer);
    if( npc )
        dat1_buildcache_npc_add(dat1_buildcache, npc_id, npc);

    RSCache_FileListDatIndexedFree(filelist_indexed);
    return npc;
}

void
dat1_buildcache_idk_add(
    struct Dat1BuildCache* dat1_buildcache,
    int idk_id,
    struct RSCache_Dat1ConfigIdk* idk)
{
    struct MapEntry_ConfigIdk* entry;

    assert(dat1_buildcache);
    assert(idk);

    dat1_hmap_prepare_insert(&dat1_buildcache->idk_hmap);
    entry = (struct MapEntry_ConfigIdk*)hmap_search(
        dat1_buildcache->idk_hmap, &idk_id, HMAP_INSERT);
    assert(entry && "Idk must be inserted into hmap");

    if( entry->idk )
        RSCache_Dat1ConfigIdkFree(entry->idk);

    entry->id = idk_id;
    entry->idk = idk;
}

struct RSCache_Dat1ConfigIdk*
dat1_buildcache_idk_get(
    struct Dat1BuildCache* dat1_buildcache,
    int idk_id)
{
    struct MapEntry_ConfigIdk* entry;

    assert(dat1_buildcache);

    entry = (struct MapEntry_ConfigIdk*)hmap_search(
        dat1_buildcache->idk_hmap, &idk_id, HMAP_FIND);
    if( !entry )
        return NULL;
    return entry->idk;
}

bool
dat1_buildcache_idk_has(
    struct Dat1BuildCache* dat1_buildcache,
    int idk_id)
{
    return dat1_buildcache_idk_get(dat1_buildcache, idk_id) != NULL;
}

void
dat1_buildcache_idks_cleanup(struct Dat1BuildCache* dat1_buildcache)
{
    struct HMapIter* iter;
    struct MapEntry_ConfigIdk* entry;

    assert(dat1_buildcache);
    if( !dat1_buildcache->idk_hmap )
        return;

    iter = hmap_iter_new(dat1_buildcache->idk_hmap);
    while( (entry = (struct MapEntry_ConfigIdk*)hmap_iter_next(iter)) )
    {
        if( entry->idk )
            RSCache_Dat1ConfigIdkFree(entry->idk);
    }
    hmap_iter_free(iter);

    dat1_hmap_reset(
        &dat1_buildcache->idk_hmap, sizeof(struct MapEntry_ConfigIdk), DAT1_CONFIG_MAP_CAPACITY);
}

void
dat1_buildcache_set_interfaces_store(
    struct Dat1BuildCache* dat1_buildcache,
    struct IfStore* store)
{
    assert(dat1_buildcache);
    IfStore_Free(dat1_buildcache->interfaces_store);
    dat1_buildcache->interfaces_store = store;
}

struct IfStore*
dat1_buildcache_get_interfaces_store(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->interfaces_store;
}

int
dat1_buildcache_sprite_id_alloc(struct Dat1BuildCache* dat1_buildcache)
{
    assert(dat1_buildcache);
    return dat1_buildcache->next_sprite_id++;
}

int
dat1_buildcache_sprite_ref_acquire(
    struct Dat1BuildCache* dat1_buildcache,
    char const* ref)
{
    struct ToriRS_Sprite* sprite;
    int sprite_id;

    assert(dat1_buildcache);
    assert(ref);
    if( ref[0] == '\0' )
        return -1;

    sprite_id = CacheProvider_SpriteIdByName(&dat1_buildcache->base, ref);
    if( sprite_id >= 0 && CacheProvider_SpriteHas(&dat1_buildcache->base, sprite_id) )
        return sprite_id;

    if( !dat1_buildcache->media_2d_graphics_jagfile )
        return -1;

    sprite = ToriRS_SpriteFromDat1Ref(dat1_buildcache->media_2d_graphics_jagfile, ref);
    if( !sprite )
        return -1;

    sprite_id = dat1_buildcache_sprite_id_alloc(dat1_buildcache);
    CacheProvider_SpriteAdd(&dat1_buildcache->base, sprite_id, sprite);
    CacheProvider_SpriteNameMapPut(&dat1_buildcache->base, ref, sprite_id);
    return sprite_id;
}

void
dat1_buildcache_idks_init_from_config_jagfile(struct Dat1BuildCache* dat1_buildcache)
{
    struct RSCache_FileListDat* config_jagfile;
    struct RSCache_Dat1ConfigIdkList* idk_list;
    int data_file_idx;

    assert(dat1_buildcache);

    config_jagfile = dat1_buildcache->config_jagfile;
    assert(config_jagfile);

    data_file_idx = RSCache_FileListDatFindFileByName(config_jagfile, "idk.dat");
    assert(data_file_idx != -1);

    idk_list = RSCache_Dat1ConfigIdkListNewDecode(
        config_jagfile->files[data_file_idx], config_jagfile->file_sizes[data_file_idx]);
    assert(idk_list);

    for( int i = 0; i < idk_list->idks_count; i++ )
        dat1_buildcache_idk_add(dat1_buildcache, i, idk_list->idks[i]);

    /* The decoder's list (lib:rscache); the idks were copied out above. */
    RSCACHE_FREE(idk_list->idks);
    RSCACHE_FREE(idk_list);
}
