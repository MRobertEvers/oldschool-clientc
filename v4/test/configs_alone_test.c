/*
 * Configs by itself: no GameCore, no Task, no scheduler, no platform. This test opens the two sorts
 * of cache with the cache library, reads what GameCore reads of them, and gives it over. It is
 * linked with configs/ alone and what that needs (tools/dependencies.py counts it). Every record
 * against v3's loaders: configs_test.c.
 *
 * The caches: cache.osrs243, and the one of 2004 of test/cache_2004.h.
 */
#include "configs/configs.h"
#include "cs1vm/cs1_opcode.h"
#include "datatypes/dat1_config_component.h"
#include "datatypes/dat1_config_seq.h"
#include "datatypes/dat1_config_spotanim.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_group_cache.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_soundscape.h"
#include "mem/torirs_mem.h"
#include "test/cache_2004.h"
#include "ui/ifstore.h"
#include "world/wev.h"

#include <filelist.h>
#include <rscache.h>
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
    NO_SUCH_ID = 90000,
    COINS = 995,
    LOGS = 1511,
    LOGS_NOTE = 1512
};

/* Tables with nothing in them: Configs does not look into them. */
static struct RS_Hitsplats g_hitsplats;
static struct RS_Healthbars g_healthbars;
static struct RS_Soundscapes g_soundscapes;
static struct WevConfigTable g_boats;
static struct ConfigsTables const k_tables = {
    .hitsplats = &g_hitsplats,
    .healthbars = &g_healthbars,
    .soundscapes = &g_soundscapes,
    .boats = &g_boats,
};

/* The store without a cache behind it: whoever asks it to load something gets nothing. */
static struct CacheProvider g_store;
static struct CacheProviderVTable g_no_loaders;

static struct Configs*
open_configs(char const* profile)
{
    struct RSCache cache;
    struct Configs* c;

    CHECK(RSCache_ProfileByName(profile, &cache));
    memset(&g_store, 0, sizeof(g_store));
    g_store.vtable = &g_no_loaders;
    CacheProvider_InitEngineCaches(&g_store);
    CacheProvider_SetProfile(&g_store, &cache);
    c = Configs_New(&g_store);
    CHECK(Configs_Provider(c) == &g_store);
    return c;
}

static void
close_configs(struct Configs* c)
{
    Configs_Free(c);
    CacheProvider_FreeEngineCaches(&g_store);
}

static void
check_tables(struct Configs* c)
{
    Configs_SetTables(c, &k_tables);
    CHECK(Configs_Hitsplats(c) == &g_hitsplats);
    CHECK(Configs_Healthbars(c) == &g_healthbars);
    CHECK(Configs_Soundscapes(c) == &g_soundscapes);
    CHECK(Configs_BoatTypes(c) == &g_boats);
}

/* What it says of an id that no cache has. */
static void
check_unknown(struct Configs* c)
{
    struct ToriRS_Npctype const* const npc = Configs_Npc(c, NO_SUCH_ID);

    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_NPC, NO_SUCH_ID));
    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_OBJECT, NO_SUCH_ID));
    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_LOCS, NO_SUCH_ID));
    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, NO_SUCH_ID));
    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, NO_SUCH_ID));
    CHECK(!Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, NO_SUCH_ID));
    CHECK(npc->id == NO_SUCH_ID);
    CHECK(npc->size == 1);
    CHECK(npc->models_count == 0);
    CHECK(Configs_Npc(c, NO_SUCH_ID) == npc);
    CHECK(Configs_Loc(c, NO_SUCH_ID)->size_x == 1);
    CHECK(Configs_Obj(c, NO_SUCH_ID)->cost == 1);
    CHECK(Configs_Spotanim(c, NO_SUCH_ID)->seq == -1);
    CHECK(Configs_Idk(c, NO_SUCH_ID)->model_ids_count == 0);
    CHECK(Configs_Seq(c, NO_SUCH_ID)->info.frame_count == 0);
    CHECK(Configs_Seq(c, NO_SUCH_ID + 1) == Configs_Seq(c, NO_SUCH_ID));
}

/* ---- Old School ---- */

static void
put_group(
    struct Dat2GroupCache* groups,
    struct RSCache_Dat2Disk* disk,
    int kind)
{
    struct RSCache_Dat2DiskArchive* const archive =
        RSCache_Dat2DiskArchiveNewLoad(disk, RSCACHE_DAT2_TABLE_CONFIGS, kind);

    CHECK(archive);
    RSCache_Dat2DiskArchiveInitMetadata(disk, archive); /* its records' ids */
    CHECK(Dat2GroupCache_Put(groups, RSCACHE_DAT2_TABLE_CONFIGS, kind, archive));
    RSCache_Dat2DiskArchiveFree(archive);
}

static struct ToriRS_ComponentPack*
make_components(int count)
{
    struct ToriRS_ComponentPack* const pack = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*pack));

    CHECK(pack);
    pack->components = ToriMem_Calloc(ToriMem_Assets(), (size_t)count, sizeof(*pack->components));
    CHECK(pack->components);
    pack->component_count = count;
    for( int i = 0; i < count; i++ ) /* a decoded one has all its texts, empty ones too */
        ToriRS_ComponentSetStrings(&pack->components[i], &(struct ToriRS_ComponentStringsIn){ 0 });
    return pack;
}

static void
test_dat2(void)
{
    static int const kinds[] = {
        RSCACHE_DAT2_CONFIG_KIND_LOCS,     RSCACHE_DAT2_CONFIG_KIND_NPC,
        RSCACHE_DAT2_CONFIG_KIND_OBJECT,   RSCACHE_DAT2_CONFIG_KIND_SEQUENCE,
        RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT,
    };
    struct RSCache_Dat2Disk* const disk =
        RSCache_Dat2DiskNewFromDirectoryLazyTables("cache.osrs243");
    struct Dat2GroupCache* const groups = Dat2GroupCache_New(32u << 20);
    struct Configs* const c = open_configs("osrs243");
    struct ToriRS_ComponentPack* pack;
    struct ConfigsSeq const* seq;

    CHECK(disk);
    RSCache_Dat2DiskSetProfile(disk, CacheProvider_Profile(&g_store));
    for( size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ )
        put_group(groups, disk, kinds[i]);
    Configs_SetGroupCache(c, groups);
    check_tables(c);
    CHECK(strcmp(Configs_Npc(c, 3105)->name, "Hans") == 0);
    CHECK(Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_NPC, 3105));
    CHECK(strcmp(Configs_Obj(c, COINS)->name, "Coins") == 0);
    CHECK(strcmp(Configs_Obj(c, LOGS_NOTE)->name, "Logs") == 0); /* of what it is a note of */
    CHECK(Configs_Obj(c, LOGS_NOTE)->stackable);
    seq = Configs_Seq(c, 808); /* how a player stands */
    CHECK(seq->info.frame_count > 1);
    CHECK(seq->info.frame_delays[0] >= 1);
    CHECK(seq->record);
    check_unknown(c);
    OK("Old School: an npc, an obj, a note and a sequence out of six groups");

    CHECK(!Configs_FindComponentPack(c, 149));
    CHECK(Configs_LacksComponents(c, 149));
    pack = make_components(1);
    pack->components[0].id = 149 << 16;
    Configs_SetComponents(c, 149, pack);
    CHECK(!Configs_LacksComponents(c, 149));
    CHECK(Configs_FindComponentPack(c, 149) == pack);
    CHECK(pack->components[0].id == 149 << 16);
    CHECK(Configs_TranslateComponentId(c, 149 << 16 | 3) == (149 << 16 | 3));
    OK("Old School: it says which interface it lacks, and has the one that it is given");

    close_configs(c);
    Dat2GroupCache_Free(groups);
    RSCache_Dat2DiskFree(disk);
}

/* ---- 2004 ---- */

static struct RSCache_FileListDat*
read_files(
    struct RSCache_Dat1Disk* disk,
    int which)
{
    struct RSCache_Dat1DiskArchive* const archive =
        RSCache_Dat1DiskArchiveNewLoad(disk, RSCACHE_DAT1_DISK_TABLE_CONFIGS, which);
    struct RSCache_FileListDat* files;

    CHECK(archive);
    files = RSCache_FileListDatNewFromDecode(archive->data, archive->data_size);
    CHECK(files);
    RSCache_Dat1DiskArchiveFree(archive);
    return files;
}

static int
file_of(
    struct RSCache_FileListDat* files,
    char const* name)
{
    int const at = RSCache_FileListDatFindFileByName(files, name);

    CHECK(at >= 0);
    return at;
}

/* An interface that has more than itself, and its last component. */
static int
find_interface(
    struct Configs* c,
    int* inside)
{
    int found = -1;

    for( int place = 1; place < 65535; place++ )
    {
        int const number = Configs_TranslateComponentId(c, place);

        if( number < 0 )
            continue;
        if( number == (place << 16 | place) && found < 0 )
            found = place;
        else if( number >> 16 == found )
        {
            *inside = place;
            return found;
        }
        else if( found >= 0 )
            found = number == (place << 16 | place) ? place : -1;
    }
    return -1;
}

static void
check_old_components(struct Configs* c)
{
    int inside = -1;
    int const place = find_interface(c, &inside);
    struct ToriRS_ComponentPack* pack;
    struct ToriRS_Component* it;

    CHECK(place > 0);
    CHECK(Configs_LacksComponents(c, place));
    CHECK(!Configs_LacksComponents(c, inside)); /* it is in one, and is none */
    CHECK(!Configs_FindComponentPack(c, inside));
    pack = make_components(2);
    pack->components[0].id = place;
    pack->components[0].parent_id = -1;
    pack->components[0].over_layer_id = -1;
    ToriRS_ComponentSetStrings(
        &pack->components[0],
        &(struct ToriRS_ComponentStringsIn){
            .text = "< To Lift", .active_text = "Lift", .option = "Ok" });
    it = &pack->components[1];
    it->id = inside;
    it->parent_id = place;
    it->over_layer_id = inside;
    /* "how many coins are in `inside`": the component is a number of it, the obj is none */
    it->scripts_count = 1;
    it->scripts = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*it->scripts));
    it->scripts_lengths = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*it->scripts_lengths));
    CHECK(it->scripts);
    CHECK(it->scripts_lengths);
    it->scripts[0] = ToriMem_Calloc(ToriMem_Assets(), 4, sizeof(**it->scripts));
    CHECK(it->scripts[0]);
    it->scripts_lengths[0] = 4;
    it->scripts[0][0] = CS1_OP_INV_COUNT;
    it->scripts[0][1] = inside;
    it->scripts[0][2] = COINS;
    it->scripts[0][3] = CS1_OP_RETURN;
    Configs_SetComponents(c, place, pack);
    CHECK(Configs_FindComponentPack(c, place) == pack);
    CHECK(!Configs_LacksComponents(c, place));
    CHECK(pack->components[0].id == (place << 16 | place));
    CHECK(pack->components[0].parent_id == -1);
    CHECK(strcmp(pack->components[0].text, "<lt> To Lift") == 0);
    CHECK(strcmp(pack->components[0].active_text, "Lift") == 0);
    CHECK(strcmp(pack->components[0].option, "Ok") == 0);
    CHECK(it->id == (place << 16 | inside));
    CHECK(it->parent_id == (place << 16 | place));
    CHECK(it->over_layer_id == (place << 16 | inside));
    CHECK(it->scripts[0][1] == (place << 16 | inside));
    CHECK(it->scripts[0][2] == COINS);
}

/* A frame whose length no sequence says. */
static int
find_frame_without_length(
    struct RSCache_Dat1ConfigSeqList const* all,
    int* sequence)
{
    for( int id = 0; id < all->seqs_count; id++ )
        if( all->seqs[id].frame_count > 0 && all->seqs[id].frames && !all->seqs[id].delay[0] )
        {
            *sequence = id;
            return all->seqs[id].frames[0];
        }
    return -1;
}

static void
test_dat1(void)
{
    struct RSCache_Dat1Disk* const disk = RSCache_Dat1DiskNewFromDirectory(old_cache_dir());
    char profile[32];
    struct Configs* c;
    struct RSCache_FileListDat* files;
    struct RSCache_FileListDat* interfaces;
    struct RSCache_FileListDatIndexed* locs;
    struct RSCache_Dat1ConfigSeqList* sequences;
    struct RSCache_Dat1ConfigSpotanimList* spotanims;
    struct IfStore* store;
    int sequence = -1;
    int frame;

    if( !disk )
    {
        printf("no cache of 2004 here: not tested\n");
        return;
    }
    snprintf(profile, sizeof(profile), "lc%s", old_revision());
    c = open_configs(profile);
    files = read_files(disk, RSCACHE_DAT1_CONFIG_CONFIGS);
    interfaces = read_files(disk, RSCACHE_DAT1_CONFIG_INTERFACES);
#define FILE_OF(list, name)                                                                        \
    (list)->files[file_of(list, name)], (list)->file_sizes[file_of(list, name)]
    locs = RSCache_FileListDatIndexedNewFromDecode(
        FILE_OF(files, "loc.idx"), FILE_OF(files, "loc.dat"));
    sequences = RSCache_Dat1ConfigSeqListNewDecode(FILE_OF(files, "seq.dat"));
    spotanims = RSCache_Dat1ConfigSpotanimListNewDecode(FILE_OF(files, "spotanim.dat"));
    store = IfStore_NewDat1(
        (uint8_t const*)interfaces->files[file_of(interfaces, "data")],
        (size_t)interfaces->file_sizes[file_of(interfaces, "data")],
        RSCache_Dat1ConfigComponentForm(CacheProvider_Profile(&g_store)));
    Configs_SetDat1Files(
        c,
        &(struct ConfigsDat1Files){
            .config_archive = files,
            .loc_index = locs,
            .sequences = sequences,
            .spotanims = spotanims,
            .interfaces = store,
        });
    frame = find_frame_without_length(sequences, &sequence);
    if( frame >= 0 )
        Configs_SetFrameLength(c, frame, 7);
    check_tables(c);
    CHECK(strcmp(Configs_Obj(c, COINS)->name, "Coins") == 0);
    CHECK(strcmp(Configs_Obj(c, LOGS)->name, "Logs") == 0);
    CHECK(strcmp(Configs_Npc(c, 0)->name, "Hans") == 0);
    CHECK(Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, 0));
    CHECK(Configs_Idk(c, 0)->body_part_id == 0);
    CHECK(Configs_HasRecord(c, RSCACHE_DAT2_CONFIG_KIND_LOCS, 1));
    if( frame >= 0 )
        CHECK(Configs_Seq(c, sequence)->info.frame_delays[0] == 7);
    check_unknown(c);
    OK("2004: the same out of the files of one archive; a frame that says its own length");
    check_old_components(c);
    OK("2004: an interface that it is given gets the numbers that it has here");

    close_configs(c);
    IfStore_Free(store);
    RSCache_Dat1ConfigSpotanimListFree(spotanims);
    RSCache_Dat1ConfigSeqListFree(sequences);
    RSCache_FileListDatIndexedFree(locs);
    RSCache_FileListDatFree(interfaces);
    RSCache_FileListDatFree(files);
    RSCache_Dat1DiskFree(disk);
}

int
main(void)
{
    intptr_t before;

    ToriMem_Init();
    before = ToriMem_LiveTotal();
    test_dat2();
    test_dat1();
    CHECK(ToriMem_LiveTotal() == before);
    printf("configs_alone: PASS\n");
    return 0;
}
