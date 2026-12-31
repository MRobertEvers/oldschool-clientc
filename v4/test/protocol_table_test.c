/* The protocol's name in the manifest, and the table that GameCore finds for it, for each of the
 * servers that this client can talk to: `make -C v4 test-protocol_table`. */
#include "game/protocol_table.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "revision/revision.h"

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

static struct
{
    char const* manifest;
    char const* recorded; /* NULL: the manifest's own */
    char const* table;
    int number;
} const k_servers[] = {
    { "manifests/manifest_osrs243_replay.ini", "osrs241",  "osrs241",  241 },
    { "manifests/manifest_osrs243_replay.ini", "osrsm241", "osrsm241", 241 }, /* a phone's */
    { "manifests/manifest_osrs242_replay.ini", NULL,       "osrs242",  242 },
    { "manifests/manifest_osrs243_replay.ini", NULL,       "osrs243",  243 },
    { "manifests/manifest_osrs1.ini",          NULL,       "osrs1",    1   },
    { "manifests/manifest_rs225lc.ini",        NULL,       "rs225",    225 },
    { "manifests/manifest_rs245_2lc.ini",      NULL,       "rs245_2",  245 },
    { "manifests/manifest_rs254lc.ini",        NULL,       "rs254",    254 },
    { "manifests/manifest_rs289lc.ini",        NULL,       "rs289",    289 },
};

static void
test_server(int i)
{
    struct Revision* const r = Revision_Load((struct RevisionSource){
        .manifest_path = k_servers[i].manifest, .recorded_protocol = k_servers[i].recorded });
    struct GameProtoRevTable const* const table = GameCore_FindProtocolTable(r);

    CHECK(table);
    CHECK(strcmp(table->name, k_servers[i].table) == 0);
    CHECK(table->number == k_servers[i].number);
    CHECK(table->packetin_wire(PKT_NAME_PLAYER_INFO) >= 0);
    if( r->manifest.client_version > 0 )
        CHECK(table->client_version == r->manifest.client_version);
    CHECK(GameCore_FindTransportKind(r) == NET_TRANSPORT_TCP);
    printf("ok   %s: %s, client %d\n", r->protocol, table->name, table->client_version);
    Revision_Free(r);
}

/* A name that there is no table for, and none at all: the platform says it, and ends. */
static void
test_no_table(void)
{
    struct Revision* const r = Revision_Load(
        (struct RevisionSource){ .manifest_path = "manifests/manifest_osrs243_replay.ini",
                                 .recorded_protocol = "osrs9999" });

    CHECK(strcmp(r->protocol, "osrs9999") == 0);
    CHECK(!GameCore_FindProtocolTable(r));
    CHECK(GameCore_FindTransportKind(r) == -1);
    r->protocol[0] = '\0';
    CHECK(!GameCore_FindProtocolTable(r));
    CHECK(GameCore_FindTransportKind(r) == -1);
    Revision_Free(r);
    printf("ok   no table\n");
}

int
main(void)
{
    ToriMem_Init();
    ToriMem_InstallAll();
    for( int i = 0; i < (int)(sizeof(k_servers) / sizeof(k_servers[0])); i++ )
        test_server(i);
    test_no_table();
    printf("protocol_table: PASS\n");
    return 0;
}
