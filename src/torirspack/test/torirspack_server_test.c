/*
 * The server output's formats, on data this test writes under $TMPDIR. No
 * cache and no content tree is read.
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-torirspack-server
 *
 *   - the server section: exact bytes per wire kind, the decode, and every
 *     malformed form the decoder must refuse;
 *   - a record file's two sections, the id lists, the stamp's tag;
 *   - a whole server output through RSCache_PackBuild from a small pack
 *     revconfig: the type group's files (records, a server-only record, the
 *     `[default]`), `client_ids`, a name table, the stamp; a client output
 *     stamped beside it, and the stamp check both ways;
 *   - a record the layout does not list refuses the build.
 */
#include "torirspack_policy.h"
#include "torirspack_server.h"

#include "dat2disk.h"
#include "rscache_band.h"
#include "rscache_packbuild.h"
#include "rscache_packrevconfig.h"
#include "rscache_register.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        g_checks++;                                                                    \
        if( !(cond) )                                                                  \
        {                                                                              \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                              \
    } while( 0 )

static char g_dir[512];

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];
    FILE* out;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    for( char* c = path + strlen(g_dir) + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(path, 0755);
            *c = '/';
        }
    }
    out = fopen(path, "wb");
    if( !out )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fputs(text, out);
    fclose(out);
}

static const char k_register[] =
    "[npc.blockwalk]\nserver = opcode:70:u1\n"
    "[npc.hitpoints]\nserver = opcode:77:u2\n"
    "[npc.death_drop]\nserver = opcode:151:u4\nref = obj\n"
    "[npc.label]\nserver = opcode:160:string\n"
    "[npc.stock]\nserver = opcode:200:list\ntype = obj,string,int\n"
    "[npc.desc]\nscope = client\nclient = native\n";

static struct RSCache_Register g_reg;

static int
band(const char* name)
{
    int index = RSCache_BandIndex(&g_reg, name);

    if( index < 0 )
    {
        fprintf(stderr, "the test register has no %s\n", name);
        exit(2);
    }
    return index;
}

/* hitpoints 300, death_drop -1, label "ab", stock [(526,"x",7), (995,"",-2)] */
static void
sample(struct RSCache_BandRecord* r)
{
    struct RSCache_BandValue tuple[3];

    RSCache_BandRecordReset(r);
    RSCache_BandRecordSet(r, band("hitpoints"), 300);
    RSCache_BandRecordSet(r, band("death_drop"), -1);
    RSCache_BandRecordSetString(r, band("label"), "ab");
    memset(tuple, 0, sizeof(tuple));
    tuple[0].i = 526;
    tuple[1].s = (char*)"x";
    tuple[2].i = 7;
    RSCache_BandRecordAppendTuple(r, band("stock"), tuple, 3);
    tuple[0].i = 995;
    tuple[1].s = (char*)"";
    tuple[2].i = -2;
    RSCache_BandRecordAppendTuple(r, band("stock"), tuple, 3);
}

static const uint8_t k_sample_section[] = {
    0, 0, 0, 77,  0, 0, 1, 44,             /* hitpoints: s32 300 */
    0, 0, 0, 151, 0xFF, 0xFF, 0xFF, 0xFF,  /* death_drop: s32 -1 */
    0, 0, 0, 160, 'a', 'b', 0,             /* label: "ab" */
    0, 0, 0, 200, 0, 0, 0, 2,              /* stock: 2 tuples */
    0, 0, 2, 14, 'x', 0, 0, 0, 0, 7,       /*   526, "x", 7 */
    0, 0, 3, 227, 0, 0xFF, 0xFF, 0xFF, 0xFE, /* 995, "", -2 */
    0, 0, 0, 0,                            /* terminator */
};

static void
test_section(void)
{
    struct RSCache_BandRecord r;
    struct RSCache_BandRecord back;
    uint8_t out[256];
    uint32_t size;
    uint8_t bad[sizeof(k_sample_section)];

    CHECK(RSCache_RegisterParse(&g_reg, "npc", k_register, sizeof(k_register) - 1) == 6);
    CHECK(g_reg.band_count == 5);

    sample(&r);
    CHECK(TorirsPack_SectionBound(&g_reg, &r) <= sizeof(out));
    size = TorirsPack_SectionEncode(&g_reg, &r, out, sizeof(out));
    CHECK(size == sizeof(k_sample_section));
    CHECK(size == sizeof(k_sample_section) && memcmp(out, k_sample_section, size) == 0);

    RSCache_BandRecordReset(&back);
    CHECK(TorirsPack_SectionDecode(&g_reg, &back, out, size) == (int)size);
    CHECK(TorirsPack_BandRecordDiff(&g_reg, &r, &back) == -1);
    RSCache_BandRecordFree(&back);

    /* A u1 field is 32 bits here too. */
    {
        struct RSCache_BandRecord one;
        static const uint8_t want[] = { 0, 0, 0, 70, 0, 0, 0, 1, 0, 0, 0, 0 };

        RSCache_BandRecordReset(&one);
        RSCache_BandRecordSet(&one, band("blockwalk"), 1);
        size = TorirsPack_SectionEncode(&g_reg, &one, out, sizeof(out));
        CHECK(size == sizeof(want) && memcmp(out, want, sizeof(want)) == 0);
        /* A different value is a difference. */
        RSCache_BandRecordSet(&one, band("blockwalk"), 0);
        RSCache_BandRecordReset(&back);
        CHECK(TorirsPack_SectionDecode(&g_reg, &back, want, sizeof(want)) == (int)sizeof(want));
        CHECK(TorirsPack_BandRecordDiff(&g_reg, &one, &back) == band("blockwalk"));
        RSCache_BandRecordFree(&back);
        RSCache_BandRecordFree(&one);
    }

    /* Nothing stated: no section at all. */
    {
        struct RSCache_BandRecord none;

        RSCache_BandRecordReset(&none);
        CHECK(TorirsPack_SectionEncode(&g_reg, &none, out, sizeof(out)) == 0);
        /* A list stated with no tuples is stated. */
        RSCache_BandRecordAppendTuple(&none, band("stock"), NULL, 0);
        size = TorirsPack_SectionEncode(&g_reg, &none, out, sizeof(out));
        CHECK(size == 12);
        RSCache_BandRecordReset(&back);
        CHECK(TorirsPack_SectionDecode(&g_reg, &back, out, size) == 12);
        CHECK(TorirsPack_BandRecordDiff(&g_reg, &none, &back) == -1);
        RSCache_BandRecordFree(&back);
        RSCache_BandRecordFree(&none);
    }

    /* Refused: cut short anywhere, an undeclared opcode, opcodes out of order. */
    for( uint32_t cut = 0; cut < sizeof(k_sample_section); cut++ )
    {
        RSCache_BandRecordReset(&back);
        CHECK(TorirsPack_SectionDecode(&g_reg, &back, k_sample_section, cut) == -1);
        RSCache_BandRecordFree(&back);
    }
    memcpy(bad, k_sample_section, sizeof(bad));
    bad[3] = 78;
    RSCache_BandRecordReset(&back);
    CHECK(TorirsPack_SectionDecode(&g_reg, &back, bad, sizeof(bad)) == -1);
    RSCache_BandRecordFree(&back);
    memcpy(bad, k_sample_section, sizeof(bad));
    bad[11] = 70; /* death_drop's opcode becomes 70, below hitpoints' 77 */
    RSCache_BandRecordReset(&back);
    CHECK(TorirsPack_SectionDecode(&g_reg, &back, bad, sizeof(bad)) == -1);
    RSCache_BandRecordFree(&back);
    /* Trailing bytes are the caller's to see: consumed stops at the 0. */
    {
        uint8_t longer[sizeof(k_sample_section) + 3];

        memcpy(longer, k_sample_section, sizeof(k_sample_section));
        memset(longer + sizeof(k_sample_section), 9, 3);
        RSCache_BandRecordReset(&back);
        CHECK(TorirsPack_SectionDecode(&g_reg, &back, longer, sizeof(longer)) ==
              (int)sizeof(k_sample_section));
        RSCache_BandRecordFree(&back);
    }
    RSCache_BandRecordFree(&r);
}

static void
test_record_ids_tag(void)
{
    static const uint8_t client[] = { 2, 0x10, 0x20, 0 };
    static const uint8_t section[] = { 0, 0, 0, 77, 0, 0, 0, 5, 0, 0, 0, 0 };
    uint32_t size = 0;
    uint8_t* record;
    uint32_t ids[4] = { 1, 5, 0x01000000u, 0x7FFFFFFFu };
    uint32_t back[4];
    uint8_t list[32];
    struct TorirsPack_Wide wide;
    char tag[RSCACHE_PACKSTAMP_TAG_MAX + 1];

    record = TorirsPack_RecordJoin(client, sizeof(client), section, sizeof(section), &size);
    CHECK(size == sizeof(client) + sizeof(section));
    CHECK(memcmp(record, client, sizeof(client)) == 0);
    CHECK(memcmp(record + sizeof(client), section, sizeof(section)) == 0);
    free(record);
    record = TorirsPack_RecordJoin(client, sizeof(client), NULL, 0, &size);
    CHECK(size == sizeof(client) && memcmp(record, client, size) == 0);
    free(record);
    record = TorirsPack_RecordJoin(NULL, 0, section, sizeof(section), &size);
    CHECK(size == 1 + sizeof(section) && record[0] == 0);
    free(record);

    CHECK(TorirsPack_IdsEncode(ids, 4, list, sizeof(list)) == 20);
    CHECK(list[3] == 4 && list[4 + 12] == 0x7F);
    CHECK(TorirsPack_IdsDecode(list, 20, back, 4) == 4);
    CHECK(back[0] == 1 && back[2] == 0x01000000u && back[3] == 0x7FFFFFFFu);
    CHECK(TorirsPack_IdsDecode(list, 19, NULL, 0) == -1);
    CHECK(TorirsPack_IdsDecode(list, 3, NULL, 0) == -1);
    list[8 + 3] = 1; /* 1, 1: not ascending */
    list[8] = list[9] = list[10] = 0;
    CHECK(TorirsPack_IdsDecode(list, 20, NULL, 0) == -1);
    CHECK(TorirsPack_IdsEncode(NULL, 0, list, sizeof(list)) == 4);
    CHECK(TorirsPack_IdsDecode(list, 4, NULL, 0) == 0);

    memset(&wide, 0, sizeof(wide));
    CHECK(TorirsPack_StampTag(&wide, tag, sizeof(tag)) == 5 && strcmp(tag, "wide=") == 0);
    snprintf(wide.types[0], sizeof(wide.types[0]), "npc");
    snprintf(wide.types[1], sizeof(wide.types[1]), "loc");
    wide.count = 2;
    TorirsPack_StampTag(&wide, tag, sizeof(tag));
    CHECK(strcmp(tag, "wide=loc npc") == 0);
    wide.all = 1;
    TorirsPack_StampTag(&wide, tag, sizeof(tag));
    CHECK(strcmp(tag, "wide=all") == 0);
}

struct Loaded
{
    struct TorirsPack_Policy policy;
    struct RSCache_PackRevPolicy rs;
    struct RSCache_PackRevConfig config;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
};

static void
load(
    struct Loaded* l,
    const char* rel)
{
    struct RSCache_PackRevLoadOptions options;
    char path[1024];

    memset(l, 0, sizeof(*l));
    TorirsPack_PolicyInit(&l->policy, &l->rs);
    memset(&options, 0, sizeof(options));
    options.policy = &l->rs;
    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    l->result = RSCache_PackRevLoad(path, &options, &l->config, &l->err);
    if( l->result != RSCACHE_PACKREV_OK )
        fprintf(stderr, "load %s: %s\n", rel, l->err.message);
}

static void
write_world(void)
{
    put("w/pack_revconfig_w.ini",
        "[pack]\nrevision = 243\nepoch = dat2\n"
        "[dat2_pack:client]\nmaster_index = 255\n2 = 2_client.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = 2_server.pack\n32 = 32_server.pack\n");
    put("w/2_client.pack", "9 = npc @ npc.compack\n");
    put("w/2_server.pack", "9 = npc @ npc.compack npc.server.compack\n");
    put("w/32_server.pack", "0 = stamp\n1 = client_ids\n2 = stat @ stat.pack\n");
    put("w/npc.compack", "0=hans\n1=man\n3=guard\n");
    put("w/npc.server.compack", "; ours, server only\nbank_ghost\n");
    put("w/stat.pack", "// skills\n0=attack\n3=hitpoints\n");
    /* the client output's bytes, for RSCache_PackFileSourceNew */
    put("src/2/npc/hans", "\x02\x10");
    put("src/2/npc/man", "\x03");
    put("src/2/npc/guard", "\x04");
}

/* group (index, group) of `dir`'s files, or count -1 */
static void
files_of(
    const char* dir,
    int index,
    int group,
    struct TorirsPack_GroupFiles* out)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);

    memset(out, 0, sizeof(*out));
    if( !disk || !TorirsPack_GroupFilesLoad(disk, index, group, out) )
        out->count = -1;
    RSCache_Dat2DiskFree(disk);
}

static void
test_build(void)
{
    struct Loaded l;
    struct TorirsPack_Server* server;
    struct RSCache_BandRecord r;
    struct RSCache_BandRecord d;
    struct RSCache_PackStamp stamp;
    struct RSCache_PackStamp back;
    struct RSCache_PackRevError err;
    struct TorirsPack_GroupFiles files;
    char server_dir[700];
    char client_dir[700];
    char src[700];
    char tag[RSCACHE_PACKSTAMP_TAG_MAX + 1];
    uint32_t tag_length;
    uint32_t server_crc = 0;
    uint32_t client_crc = 0;
    uint32_t actual = 0;
    static const uint8_t hans[] = { 2, 0x10, 0 };
    static const uint8_t man[] = { 0 };
    static const uint8_t guard[] = { 4, 0 };
    int output;

    write_world();
    load(&l, "w/pack_revconfig_w.ini");
    CHECK(l.result == RSCACHE_PACKREV_OK);
    if( l.result != RSCACHE_PACKREV_OK )
        return;
    output = RSCache_PackRevOutputNamed(&l.config, "server");
    CHECK(output >= 0);

    /* The client output first: its master CRC goes into both stamps. */
    snprintf(client_dir, sizeof(client_dir), "%s/client", g_dir);
    snprintf(server_dir, sizeof(server_dir), "%s/server", g_dir);
    snprintf(src, sizeof(src), "%s/src", g_dir);
    mkdir(client_dir, 0755);
    mkdir(server_dir, 0755);
    {
        struct RSCache_PackSource* files_source = RSCache_PackFileSourceNew(src);
        struct RSCache_PackBuildOptions options;

        memset(&options, 0, sizeof(options));
        CHECK(RSCache_PackBuild(&l.config, "client", files_source, client_dir, &options,
                                &client_crc, &err));
        RSCache_PackFileSourceFree(files_source);
    }
    memset(&l.policy.wide, 0, sizeof(l.policy.wide));
    tag_length = TorirsPack_StampTag(&l.policy.wide, tag, sizeof(tag));
    RSCache_PackStampInit(&stamp, l.config.hash, client_crc, tag, tag_length);
    CHECK(TorirsPack_StampWriteClient(client_dir, &stamp));

    server = TorirsPack_ServerNew(&l.config, output);
    CHECK(TorirsPack_ServerDeclare(server, "npc"));
    CHECK(!TorirsPack_ServerDeclare(server, "obj"));
    CHECK(TorirsPack_ServerAddBody(server, "npc", 0, "hans", hans, sizeof(hans)));
    CHECK(TorirsPack_ServerAddBody(server, "npc", 1, "man", man, sizeof(man)));
    CHECK(TorirsPack_ServerAddBody(server, "npc", 3, "guard", guard, sizeof(guard)));
    /* a body must end with its opcode 0 */
    CHECK(!TorirsPack_ServerAddBody(server, "npc", 3, "guard", guard, 1));
    sample(&r);
    CHECK(TorirsPack_ServerAddBand(server, "npc", 0, "hans", &g_reg, &r));
    /* A server-only record: a band, no body. */
    CHECK(TorirsPack_ServerAddBand(server, "npc", 0x01000000, "bank_ghost", &g_reg, &r));
    RSCache_BandRecordReset(&d);
    RSCache_BandRecordSet(&d, band("hitpoints"), 10);
    CHECK(TorirsPack_ServerAddBand(server, "npc", -1, "default", &g_reg, &d));
    CHECK(TorirsPack_ServerBuild(server, &stamp, server_dir, &server_crc, &err));
    if( err.message[0] )
        fprintf(stderr, "build: %s\n", err.message);
    TorirsPack_ServerFree(server);

    /* index 2 group 9: the records, the [default] at 0x00FFFFFF in id order */
    files_of(server_dir, 2, 9, &files);
    CHECK(files.count == 5);
    if( files.count == 5 )
    {
        CHECK(files.ids[0] == 0 && files.ids[1] == 1 && files.ids[2] == 3);
        CHECK(files.ids[3] == TORIRSPACK_DEFAULT_RECORD && files.ids[4] == 0x01000000u);
        /* hans: body, then the section */
        CHECK(files.sizes[0] == sizeof(hans) + sizeof(k_sample_section));
        CHECK(memcmp(files.data[0], hans, sizeof(hans)) == 0);
        CHECK(memcmp(files.data[0] + sizeof(hans), k_sample_section, sizeof(k_sample_section)) ==
              0);
        /* man and guard: their bodies alone */
        CHECK(files.sizes[1] == 1 && files.data[1][0] == 0);
        CHECK(files.sizes[2] == 2 && memcmp(files.data[2], guard, 2) == 0);
        /* [default]: the empty client section, then hitpoints 10 */
        CHECK(files.sizes[3] == 1 + 12 && files.data[3][0] == 0 && files.data[3][8] == 10);
        /* the server-only record: the empty client section, then the section */
        CHECK(files.sizes[4] == 1 + sizeof(k_sample_section) && files.data[4][0] == 0);
        CHECK(memcmp(files.data[4] + 1, k_sample_section, sizeof(k_sample_section)) == 0);
    }
    TorirsPack_GroupFilesFree(&files);

    /* client_ids, stat, stamp: found by name */
    {
        struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
        int index = -1;
        int group = -1;
        uint32_t ids[8];

        CHECK(disk != NULL);
        CHECK(TorirsPack_FindNamedGroup(disk, "client_ids", &index, &group));
        CHECK(index == 32 && group == 1);
        CHECK(TorirsPack_GroupFilesLoad(disk, index, group, &files));
        CHECK(files.count == 1 && files.ids[0] == 9);
        CHECK(files.count == 1 && TorirsPack_IdsDecode(files.data[0], files.sizes[0], ids, 8) == 3);
        CHECK(ids[0] == 0 && ids[1] == 1 && ids[2] == 3);
        TorirsPack_GroupFilesFree(&files);
        CHECK(TorirsPack_FindNamedGroup(disk, "stat", &index, &group));
        CHECK(index == 32 && group == 2);
        CHECK(TorirsPack_GroupFilesLoad(disk, index, group, &files));
        CHECK(files.count == 2 && files.ids[0] == 0 && files.ids[1] == 3);
        CHECK(files.count == 2 && files.sizes[1] == 9 && memcmp(files.data[1], "hitpoints", 9) == 0);
        TorirsPack_GroupFilesFree(&files);
        /* index 2 holds records: no name hashes, so nothing is found there */
        CHECK(!TorirsPack_FindNamedGroup(disk, "npc", &index, &group));
        RSCache_Dat2DiskFree(disk);
    }
    CHECK(TorirsPack_StampReadServer(server_dir, &back));
    CHECK(RSCache_PackStampMatch(&back, &stamp));
    CHECK(TorirsPack_StampReadClient(client_dir, &back, &actual));
    CHECK(actual == client_crc && RSCache_PackStampMatch(&back, &stamp));

    /* A record no table of the server output names refuses the build. */
    {
        char other[700];

        snprintf(other, sizeof(other), "%s/server2", g_dir);
        mkdir(other, 0755);
        server = TorirsPack_ServerNew(&l.config, output);
        CHECK(TorirsPack_ServerDeclare(server, "npc"));
        CHECK(TorirsPack_ServerAddBody(server, "npc", 7, "stranger", man, sizeof(man)));
        CHECK(!TorirsPack_ServerBuild(server, &stamp, other, &server_crc, &err));
        TorirsPack_ServerFree(server);
        /* ...and so does a known name at another id */
        server = TorirsPack_ServerNew(&l.config, output);
        CHECK(TorirsPack_ServerDeclare(server, "npc"));
        CHECK(TorirsPack_ServerAddBody(server, "npc", 2, "guard", man, sizeof(man)));
        CHECK(!TorirsPack_ServerBuild(server, &stamp, other, &server_crc, &err));
        TorirsPack_ServerFree(server);
    }

    RSCache_BandRecordFree(&r);
    RSCache_BandRecordFree(&d);
    RSCache_PackRevFree(&l.config);
    TorirsPack_PolicyFree(&l.policy);
}

int
main(void)
{
    const char* tmp = getenv("TMPDIR");
    char command[700];

    snprintf(g_dir, sizeof(g_dir), "%s/torirspack_server_test_%d", tmp && *tmp ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);
    test_section();
    test_record_ids_tag();
    test_build();
    snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
    if( system(command) != 0 )
        fprintf(stderr, "could not remove %s\n", g_dir);
    printf("torirspack server: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
