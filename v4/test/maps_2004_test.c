/*
 * The maps that a server of 225 sends with the game's packets, from their pieces to the read of
 * one: `make -C v4 test-server_maps`.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/server_maps.h"
#include "session/map_files.h"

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

enum
{
    LUMBRIDGE = 50 << 8 | 50,
    VARROCK = 50 << 8 | 53
};

static char const k_text[] = "the ground of Lumbridge, the ground of Lumbridge";
/* That text's size, and it as bzip2 without its head, as the server has a map. */
static uint8_t const k_packed[] = {
    0x00, 0x00, 0x00, 0x30, 0x31, 0x41, 0x59, 0x26, 0x53, 0x59, 0x8b, 0x0a, 0x1e, 0xab, 0x00,
    0x00, 0x15, 0x15, 0x80, 0x40, 0x04, 0x00, 0x04, 0x17, 0xe3, 0x96, 0x00, 0x20, 0x00, 0x20,
    0xaa, 0xa3, 0x4f, 0x53, 0xd2, 0x69, 0xe9, 0x32, 0x14, 0xc0, 0x01, 0x34, 0x94, 0xa5, 0x16,
    0x87, 0xaa, 0x52, 0x94, 0xcb, 0x0b, 0xb4, 0xd3, 0x67, 0x4b, 0x36, 0xbb, 0x31, 0xb6, 0x1f,
    0x8b, 0xb9, 0x22, 0x9c, 0x28, 0x48, 0x45, 0x85, 0x0f, 0x55, 0x80
};

static void
add(
    struct MapFiles* m,
    int square,
    bool locs,
    int from,
    int count)
{
    MapFiles_AddPiece(m, square, locs, from, (int)sizeof(k_packed), k_packed + from, count);
}

static void
test_pieces(void)
{
    int const all = (int)sizeof(k_packed);
    struct MapFiles m = { 0 };
    struct MapFile file;

    /* Two at once, and one of them backwards. */
    add(&m, LUMBRIDGE, false, 20, all - 20);
    add(&m, LUMBRIDGE, true, 0, 10);
    add(&m, LUMBRIDGE, false, 0, 20);
    CHECK(!MapFiles_TakeComplete(&m, &file));
    MapFiles_MarkComplete(&m, LUMBRIDGE, false);
    CHECK(MapFiles_TakeComplete(&m, &file));
    CHECK(file.square == LUMBRIDGE && !file.locs && file.size == all);
    CHECK(memcmp(file.bytes, k_packed, sizeof(k_packed)) == 0);
    ToriMem_Free(ToriMem_Net(), file.bytes);
    CHECK(!MapFiles_TakeComplete(&m, &file));
    printf("ok   a map in pieces, between those of another\n");

    /* A piece that is outside is left out, and the end of one that nobody knows is nothing. */
    MapFiles_AddPiece(&m, LUMBRIDGE, true, 8, 10, k_packed, 4);
    MapFiles_MarkComplete(&m, VARROCK, true);
    CHECK(!MapFiles_TakeComplete(&m, &file));
    add(&m, LUMBRIDGE, true, 10, all - 10);
    MapFiles_MarkComplete(&m, LUMBRIDGE, true);
    CHECK(MapFiles_TakeComplete(&m, &file));
    CHECK(file.locs && memcmp(file.bytes, k_packed, sizeof(k_packed)) == 0);
    ToriMem_Free(ToriMem_Net(), file.bytes);
    add(&m, VARROCK, true, 0, 10);
    MapFiles_Clear(&m);
    MapFiles_MarkComplete(&m, VARROCK, true);
    CHECK(!MapFiles_TakeComplete(&m, &file));
    MapFiles_Clear(&m);
    printf("ok   after another login nothing is left of the last one's\n");
}

static void
test_reads(void)
{
    struct ServerMaps g = { 0 };
    struct RSCache_Dat1DiskArchive* map;

    CHECK(!ServerMaps_ReadFile(&g, LUMBRIDGE, false, &map));
    ServerMaps_StoreFile(&g, LUMBRIDGE, true, NULL, 0);
    CHECK(!ServerMaps_ReadFile(&g, LUMBRIDGE, false, &map));
    CHECK(ServerMaps_ReadFile(&g, LUMBRIDGE, true, &map));
    CHECK(!map);
    printf("ok   a read waits until the map was given, and one that there is not is none\n");

    ServerMaps_StoreFile(&g, LUMBRIDGE, false, "nonsense", 8);
    CHECK(ServerMaps_ReadFile(&g, LUMBRIDGE, false, &map));
    CHECK(!map);
    ServerMaps_StoreFile(&g, LUMBRIDGE, false, k_packed, (int)sizeof(k_packed));
    for( int i = 0; i < 2; i++ )
    {
        CHECK(ServerMaps_ReadFile(&g, LUMBRIDGE, false, &map));
        CHECK(map && map->data_size == (int)strlen(k_text));
        CHECK(memcmp(map->data, k_text, strlen(k_text)) == 0);
        RSCache_Dat1DiskArchiveFree(map);
    }
    ServerMaps_Free(&g);
    printf("ok   it is unpacked at each read\n");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    test_pieces();
    test_reads();
    printf("old_maps: PASS\n");
    return 0;
}
