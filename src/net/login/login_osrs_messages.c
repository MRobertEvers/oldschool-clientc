#include "login_osrs_messages.h"

#include "log/torirs_log.h"
#include "net/isaac.h"
#include "net/net.h"
#include "net/system_random.h"
#include "net/torirs_control.h"

#include <assert.h>
#include <rsbuffer.h>
#include <stdlib.h>
#include <string.h>
#include <xteas.h>

/** Payload of LoginResponse.Ok, in bytes:
 *   p1 authenticator kind, p4 authenticator code
 *   p1 staffModLevel, p1 playerMod, p2 index, p1 member
 *   p8 accountHash, p8 userId, p8 userHash                                  */
#define LOGIN_OSRS_OK_BODY_BYTES 34

static uint8_t g_login_uid192[OSRS_LOGIN_UUID_BYTES];

void
login_osrs_set_uid192(uint8_t const* data)
{
    assert(data);
    memcpy(g_login_uid192, data, sizeof(g_login_uid192));
}

/* --- the seeds ----------------------------------------------------------- */

void
login_osrs_make_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4])
{
    assert(net);
    assert(seed);
    SystemRandom_FillBytes(seed, 4 * sizeof(*seed));
    if( net->seed_fn )
        net->seed_fn(net->seed_user, seed);
}

void
login_osrs_seed_ciphers(
    int32_t const seed[4],
    struct Isaac* client_to_server,
    struct Isaac* server_to_client)
{
    int32_t own[4];
    int32_t servers[4];

    assert(seed);
    assert(client_to_server);
    assert(server_to_client);
    for( int i = 0; i < 4; i++ )
    {
        own[i] = seed[i];
        servers[i] = seed[i] + 50;
    }
    isaac_seed(client_to_server, (int*)own, 4);
    isaac_seed(server_to_client, (int*)servers, 4);
}

int
login_osrs_can_present_seed(struct ToriRS_Network const* net)
{
    assert(net);
    return net->reconnect && net->has_prev_seed && net->rev->reconnect_kind == NET_RECONNECT_SEED;
}

/* --- what the client writes ---------------------------------------------- */

int
login_osrs_write_hello(uint8_t* out)
{
    assert(out);
    out[0] = OSRS_LOGIN_INIT_GAME_CONNECTION;
    return 1;
}

struct LoginOsrsRequest
login_osrs_request_from(struct ToriRS_Network* net)
{
    assert(net);
    return (struct LoginOsrsRequest){
        .rsa = &net->rsa,
        .rev = net->rev,
        .pack_revconfig = net->pack_revconfig,
        .stock = net->login_stock,
        .lowmem = net->lowmem,
        .client_type = net->client_type,
        .platform_type = net->platform_type,
        .archive_crc = net->archive_crc,
        .archive_crc_count = net->archive_crc_count,
        .username = net->username,
        .password = net->password,
        .auth_type = net->login_auth_type == 2 ? OSRS_LOGIN_AUTH_TOKEN : OSRS_LOGIN_AUTH_PASSWORD,
        .holds_no_state = net->resume_in_flight,
        .has_system_seed = !net->seed_fn,
    };
}

/*
 * Host platform stats.
 *
 * A real client reports its OS, JVM, GPU and CPU here and a real server files
 * it for analytics; nothing in the protocol depends on the values. What DOES
 * depend on them is the length — the decoder reads every field in order, so a
 * field skipped here shifts the reader onto the client type, the reflection
 * constant and the whole CRC block. That is why this writes all of them,
 * zeroed, rather than "the ones that matter".
 *
 * `gjstr2` fields are version-prefixed strings: a leading 0 byte, then the
 * NUL-terminated text.
 */
static void
write_host_platform_stats(struct RSCache_Buffer* b)
{
    p1(b, 9);      /* version */
    p1(b, 3);      /* osType: 3 = mac */
    p1(b, 1);      /* os64Bit */
    p2_12(b, 0);   /* osVersion */
    p1(b, 0);      /* javaVendor */
    p1(b, 17);     /* javaVersionMajor */
    p1(b, 0);      /* javaVersionMinor */
    p1(b, 0);      /* javaVersionPatch */
    p1(b, 1);      /* applet == 0 means "is an applet"; 1 = standalone */
    p2_12(b, 512); /* javaMaxMemoryMb */
    p1(b, 8);      /* javaAvailableProcessors */
    p1(b, 0);      /* systemMemory (p3) */
    p2_12(b, 0);
    p2_12(b, 0); /* systemSpeed */
    for( int i = 0; i < 4; i++ )
    {
        /* gpuDxName, gpuGlName, gpuDxVersion, gpuGlVersion */
        p1(b, 0);
        p1(b, 0);
    }
    p1(b, 0);    /* gpuDriverMonth */
    p2_12(b, 0); /* gpuDriverYear */
    p1(b, 0);
    p1(b, 0); /* cpuManufacturer */
    p1(b, 0);
    p1(b, 0); /* cpuBrand */
    p1(b, 1); /* cpuCount1 */
    p1(b, 1); /* cpuCount2 */
    p4_1234(b, 0);
    p4_1234(b, 0);
    p4_1234(b, 0); /* cpuFeatures */
    p4_1234(b, 0); /* cpuSignature */
    p1(b, 0);
    p1(b, 0); /* clientName */
    p1(b, 0);
    p1(b, 0); /* deviceName */
}

/*
 * The ToriRS agreement (login_osrs_block.h), after the username of a block
 * whose subVersion is ours: the revision this client speaks (osrs243_<set>
 * when it read its cache with wide ids) and the pack revconfig its cache was
 * built from. Both are always stated -- the app says which pack, or
 * OSRS_LOGIN_PACK_NONE -- and the server compares both, which is the check a
 * cache JS5 filled, with no pack.stamp to read at boot, still meets.
 */
static void
write_agreement(
    struct RSCache_Buffer* b,
    struct LoginOsrsRequest const* request)
{
    assert(request->rev->name);
    assert(request->rev->name[0]);
    assert(strlen(request->rev->name) < OSRS_LOGIN_AGREEMENT_NAME_MAX);
    /* ToriRS_Network_SetPackRevconfig bounds it; empty is "never stated". */
    assert(request->pack_revconfig[0]);
    pjstr(b, request->rev->name);
    pjstr(b, request->pack_revconfig);
}

int
login_osrs_write_request(
    struct LoginOsrsRequest const* request,
    uint8_t* out)
{
    uint8_t rsabuf[512];
    uint8_t enc[512];
    uint8_t body[2048];
    struct RSCache_Buffer rbuf;
    struct RSCache_Buffer bbuf;
    struct RSCache_Buffer obuf;

    assert(request);
    assert(request->rsa);
    assert(request->seed);
    assert(request->username);
    assert(request->password);
    assert(out);

    /* --- RSA plaintext ------------------------------------------------- */
    RSCache_BufferInit(&rbuf, rsabuf, sizeof(rsabuf));
    p1(&rbuf, 1); /* encryptionCheck */
    for( int i = 0; i < 4; i++ )
        p4_1234(&rbuf, request->seed[i]);
    p8_12345678(&rbuf, (int64_t)request->session_id);
    if( request->prev_seed )
    {
        /*
         * GAMERECONNECT's authentication section: the seed the previous
         * session's ciphers ran on, and nothing else.
         *
         * RSProt splits the two decoders exactly here (GameReconnectDecoder's
         * decodeAuthentication reads four ints where GameLoginDecoder reads
         * the OTP discriminator, the auth type and the password) — everything
         * around it, header and XTEA body alike, is byte-identical between the
         * two. Presenting the old key is what lets a server hand the character
         * back without a password round trip.
         */
        for( int i = 0; i < 4; i++ )
            p4_1234(&rbuf, request->prev_seed[i]);
    }
    else
    {
        /* OTP_NONE, whose four payload bytes the decoder skips without reading. */
        p1(&rbuf, OSRS_LOGIN_OTP_NONE);
        p4_1234(&rbuf, 0);
        /* The deob writes class660.field7035 and the one-time login token
         * here when it signed in through the launcher, and field7040 and the
         * password otherwise (client.java's login state machine). */
        p1(&rbuf, request->auth_type);
        pjstr(&rbuf, request->password);
    }

    int enclen = rsa_crypt(request->rsa, rsabuf, rbuf.position, enc, sizeof(enc));
    if( enclen <= 0 )
    {
        TORIRS_ERR("osrs login: rsa encrypt failed\n");
        return 0;
    }

    /* --- XTEA body ----------------------------------------------------- */
    RSCache_BufferInit(&bbuf, body, sizeof(body));
    pjstr(&bbuf, request->username);
    if( !request->stock )
        write_agreement(&bbuf, request);
    /* packedClientSettings (deob client.java 1349): resizable << 1 | low
     * detail -- resizable, and the low-memory mode as the app set it. */
    p1(&bbuf, 0x2 | (request->lowmem ? 0x1 : 0));
    p2_12(&bbuf, 765); /* width  */
    p2_12(&bbuf, 503); /* height */
    for( int i = 0; i < OSRS_LOGIN_UUID_BYTES; i++ )
        p1(&bbuf, g_login_uid192[i]);
    pjstr(&bbuf, "");  /* siteSettings */
    p4_1234(&bbuf, 0); /* affiliate */
    p1(&bbuf, 0);      /* deepLinkCount */
    write_host_platform_stats(&bbuf);
    p1(&bbuf, 0);      /* secondClientType */
    p4_1234(&bbuf, 0); /* reflectionCheckerConst */
    {
        /* The CRC of each reference table of the cache this client runs from,
         * in the block's slots (login_osrs_block.h). A client whose app
         * stated none (ToriRS_Network_SetArchiveCrcs: no dat2 cache on this
         * side, the browser build, or a test) sends the bytes it always sent:
         * the jag checksums the revision table carries for indexes 0-8, zeros
         * for the rest -- which a server with the check off does not read,
         * and one with it on answers "game updated". */
        int const revision =
            request->rev->number ? request->rev->number : request->rev->client_version;
        struct OsrsLoginCrcLayout const layout = osrs_login_crc_layout(revision);
        uint32_t crc[TORIRS_NET_ARCHIVE_CRC_MAX];
        uint8_t block[4 * OSRS_LOGIN_CRC_MAX];
        int crc_count = request->archive_crc_count;

        memset(crc, 0, sizeof(crc));
        if( crc_count > 0 )
            memcpy(crc, request->archive_crc, sizeof(crc[0]) * (size_t)crc_count);
        else
        {
            for( int i = 0; i < 9; i++ )
                crc[i] = (uint32_t)request->rev->jag_checksum[i];
            crc_count = 9;
        }
        osrs_login_crc_encode(layout, crc, crc_count, block);
        pdata(&bbuf, block, 4 * layout.count);
    }

    /* XTEA leaves any tail shorter than 8 bytes in the clear, and so does the
     * server's decrypt, so an odd length round-trips. */
    xteas_encrypt((char*)body, (int)bbuf.position, (int32_t*)request->seed);

    /* --- outer packet -------------------------------------------------- */
    RSCache_BufferInit(&obuf, out, LOGIN_OSRS_WRITTEN_MAX);
    p1(&obuf, request->prev_seed ? OSRS_LOGIN_GAMERECONNECT : OSRS_LOGIN_GAMELOGIN);
    int header_len = 4 + 4 + 4 + 1 + 1 + 1;
    p2_12(&obuf, header_len + 2 + enclen + (int)bbuf.position);
    p4_1234(&obuf, request->rev->client_version);
    /* subVersion: the ToriRS flag (net/torirs_control.h). The server sends
     * control frames only to a session whose login carried it. A reloaded
     * page presenting its resume token says it holds no game state, so the
     * server answers with a login burst rather than a resync. */
    p4_1234(
        &obuf,
        request->stock                                  ? OSRS_LOGIN_STOCK_SUBVERSION
        : request->prev_seed && request->holds_no_state ? TORIRS_CONTROL_LOGIN_SUBVERSION_FRESH
                                                        : TORIRS_CONTROL_LOGIN_SUBVERSION);
    /* serverVersion: a ToriRS server reads it (net/torirs_control.h). */
    p4_1234(
        &obuf,
        request->has_system_seed && !request->stock ? TORIRS_CONTROL_LOGIN_SYSTEM_SEED : 0);
    p1(&obuf, request->client_type);   /* clientType (LoginClientType) */
    p1(&obuf, request->platform_type); /* platformType (LoginPlatformType) */
    p1(&obuf, 0);                      /* externalAuthType */
    p2_12(&obuf, enclen);
    pdata(&obuf, enc, enclen);
    pdata(&obuf, body, bbuf.position);

    return (int)obuf.position;
}
int
login_osrs_write_proof_of_work(
    uint64_t result,
    uint8_t* out)
{
    struct RSCache_Buffer b;

    assert(out);
    RSCache_BufferInit(&b, out, LOGIN_OSRS_WRITTEN_MAX);
    p1(&b, OSRS_LOGIN_POW_REPLY);
    p2_12(&b, 8);
    p8_12345678(&b, (int64_t)result);
    return (int)b.position;
}

/* --- what the server answers --------------------------------------------- */

struct LoginOsrsAnswer
login_osrs_read_session_id(
    uint8_t const* bytes,
    int count)
{
    struct LoginOsrsAnswer answer = { .kind = LOGIN_OSRS_ANSWER_NEEDS_MORE };
    struct RSCache_Buffer b = { .data = (uint8_t*)bytes, .size = 9, .position = 0 };

    if( count < 9 )
        return answer;
    assert(bytes);
    answer.used = 9;
    answer.code = g1(&b);
    answer.session_id = (uint64_t)g8_12345678(&b);
    answer.kind = answer.code == OSRS_LOGINRES_SUCCESSFUL ? LOGIN_OSRS_ANSWER_SESSION_ID
                                                          : LOGIN_OSRS_ANSWER_NO_SESSION;
    return answer;
}

static void
read_work(
    uint8_t const* payload,
    int len,
    struct LoginOsrsAnswer* answer)
{
    struct RSCache_Buffer b = { .data = (uint8_t*)payload, .size = (uint32_t)len, .position = 0 };

    answer->work.type = g1(&b);
    if( answer->work.type != 0 )
        return;
    answer->work.version = g1(&b);
    answer->work.difficulty = g1(&b);
    answer->work.salt = (char const*)payload + b.position;
    while( b.position < b.size && g1(&b) != 0 )
        answer->work.salt_len++;
}

/*
 * The length byte over-reports by 3: RSProt adds the size of a byte and a short
 * to it, and OldSchool has apparently always done so. Reading the body by its
 * own fixed size rather than by the stated length is what keeps that harmless.
 */
static void
read_ok(
    uint8_t const* body,
    struct LoginOsrsAnswer* answer)
{
    struct RSCache_Buffer b = { .data = (uint8_t*)body,
                                .size = LOGIN_OSRS_OK_BODY_BYTES,
                                .position = 0 };

    (void)g1(&b);      /* authenticator kind */
    (void)g4_1234(&b); /* authenticator code */
    answer->staff_mod_level = g1(&b);
    (void)g1(&b); /* playerMod */
    answer->local_index = g2_12(&b);
    /* deob client.field770: kept, as the reference keeps it, for the free
     * account's friend and ignore limits. */
    answer->member = g1(&b);
}

/*
 * The first byte says which it is: a bare verdict; an OK with a body of a fixed
 * size; a challenge or a session handed back, var-short framed. Nothing is used
 * up until the whole message is here.
 *
 * RECONNECT_OK's stated length is the real one, unlike OK's: it has to be, for
 * the payload is a variable-length bit block. No index, no staff level, no
 * account fields: a reconnect restates none of it.
 */
struct LoginOsrsAnswer
login_osrs_read_answer(
    uint8_t const* bytes,
    int count)
{
    struct LoginOsrsAnswer answer = { .kind = LOGIN_OSRS_ANSWER_NEEDS_MORE };
    int len;

    if( count == 0 )
        return answer;
    assert(bytes);
    answer.code = bytes[0];
    if( answer.code == OSRS_LOGINRES_OK )
    {
        if( count < 2 + LOGIN_OSRS_OK_BODY_BYTES )
            return answer;
        read_ok(bytes + 2, &answer);
        answer.used = 2 + LOGIN_OSRS_OK_BODY_BYTES;
        answer.kind = LOGIN_OSRS_ANSWER_OK;
        return answer;
    }
    if( answer.code != OSRS_LOGINRES_PROOF_OF_WORK && answer.code != OSRS_LOGINRES_RECONNECT_OK )
    {
        answer.used = 1;
        answer.kind = LOGIN_OSRS_ANSWER_REFUSED;
        return answer;
    }
    if( count < 3 )
        return answer;
    len = (bytes[1] << 8) | bytes[2];
    if( 3 + len > LOGIN_OSRS_ANSWER_MAX )
    {
        answer.used = len;
        answer.kind = LOGIN_OSRS_ANSWER_TOO_LARGE;
        return answer;
    }
    if( count < 3 + len )
        return answer;
    answer.used = 3 + len;
    if( answer.code == OSRS_LOGINRES_PROOF_OF_WORK )
    {
        answer.kind = LOGIN_OSRS_ANSWER_PROOF_OF_WORK;
        read_work(bytes + 3, len, &answer);
        return answer;
    }
    answer.kind = LOGIN_OSRS_ANSWER_RECONNECT_OK;
    answer.player_info = bytes + 3;
    answer.player_info_len = len;
    return answer;
}
