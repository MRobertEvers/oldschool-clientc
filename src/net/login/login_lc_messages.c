#include "login_lc_messages.h"

#include "net/jbase37.h"
#include "net/net.h"
#include "net/system_random.h"

#include <assert.h>
#include <rsbuffer.h>
#include <stdlib.h>
#include <string.h>

enum
{
    HELLO = 14,
    GAMELOGIN = 16,
    GAMERECONNECT = 18,
    RSA_MAGIC = 10,
    UID = 1337,
    CHECKSUMS = 9,

    HELLO_ANSWER_BYTES = 9,
    SERVER_SEED_BYTES = 8,
    OK_BYTES = 3,

    ANSWER_TRY_AGAIN = 1,
    ANSWER_OK = 2,
    ANSWER_RECONNECT_OK = 15,
    ANSWER_OK_STAFF = 18, /* rs225's */
    ANSWER_HOP = 21
};

/* --- the seeds ----------------------------------------------------------- */

void
login_lc_default_seed(
    void* user,
    int32_t* seed)
{
    uint32_t drawn[2];

    (void)user;
    assert(seed);
    SystemRandom_FillBytes(drawn, sizeof(drawn));
    seed[0] = (int32_t)(drawn[0] % 99999999);
    seed[1] = (int32_t)(drawn[1] % 99999999);
}

void
login_lc_make_own_seed(
    struct ToriRS_Network const* net,
    int32_t seed[4])
{
    assert(net);
    assert(seed);
    if( net->seed_fn )
        net->seed_fn(net->seed_user, seed);
    else
        login_lc_default_seed(NULL, seed);
}

void
login_lc_take_server_seed(
    uint64_t server_seed,
    int32_t seed[4])
{
    assert(seed);
    seed[2] = (int32_t)(server_seed >> 32);
    seed[3] = (int32_t)(server_seed & 0xFFFFFFFF);
}

/* --- what the client writes ---------------------------------------------- */

struct LoginLcRequest
login_lc_request_from(struct ToriRS_Network const* net)
{
    assert(net);
    return (struct LoginLcRequest){
        .rsa = &net->rsa,
        .rev = net->rev,
        .lowmem = net->lowmem,
        .reconnect = net->reconnect,
        .username = net->username,
        .password = net->password,
    };
}

int
login_lc_write_hello(
    char const* username,
    uint8_t* out)
{
    assert(username);
    assert(out);
    out[0] = HELLO;
    out[1] = (uint8_t)((strtobase37(username) >> 16) & 0x1F);
    return 2;
}

/* What stands in `buffer` is encrypted, and its length is put in front. 0: it
 * would not encrypt. */
static int
encrypt_block(
    struct RSCache_Buffer* buffer,
    struct rsa const* rsa)
{
    int8_t plain[LOGIN_LC_WRITTEN_MAX];
    int length;

    assert(buffer->position > 0);
    assert(buffer->position <= sizeof(plain));
    memcpy(plain, buffer->data, buffer->position);
    length =
        rsa_crypt((struct rsa*)rsa, plain, buffer->position, buffer->data + 1, buffer->size - 2);
    if( length <= 0 || length > 254 )
        return 0;
    /* This wire uses Java BigInteger.toByteArray, a signed two's-complement
     * representation. rsa_crypt returns an unsigned magnitude. LostCity's
     * Packet.rsadec interprets an unprefixed high bit as a NEGATIVE cipher,
     * decrypts another number, then returns the misleading out-of-date reply.
     * Keep this encoding here: other login protocols use unsigned blocks. */
    if( buffer->data[1] & 0x80 )
    {
        memmove(buffer->data + 2, buffer->data + 1, (size_t)length);
        buffer->data[1] = 0;
        length++;
    }
    buffer->data[0] = (uint8_t)length;
    buffer->position = length + 1;
    return 1;
}

/*
 * The first byte is the whole of what separates a reconnect from a fresh login
 * on this wire: the client writes `reconnect ? 18 : 16` and then the same bytes
 * either way, and the server reads both with one decoder.
 *
 * A server that does not know opcode 18 drops the connection on it, which looks
 * like "the reconnect never connected". So the revision's table decides.
 */
static int
opcode_of(struct LoginLcRequest const* request)
{
    /* The seed flavour is not this block: login_osrs_messages.h writes it. */
    assert(request->rev->reconnect_kind != NET_RECONNECT_SEED);
    return request->reconnect && request->rev->reconnect_kind == NET_RECONNECT_CREDS ? GAMERECONNECT
                                                                                     : GAMELOGIN;
}

int
login_lc_write_request(
    struct LoginLcRequest const* request,
    uint8_t* out)
{
    uint8_t secret[LOGIN_LC_WRITTEN_MAX];
    struct RSCache_Buffer hidden;
    struct RSCache_Buffer block;
    int version;
    int version_bytes;

    assert(request);
    assert(request->rsa);
    assert(request->rev);
    assert(request->username);
    assert(request->password);
    assert(request->seed);
    assert(out);
    RSCache_BufferInit(&hidden, secret, sizeof(secret));
    p1(&hidden, RSA_MAGIC);
    for( int i = 0; i < 4; i++ )
        p4_1234(&hidden, request->seed[i]);
    p4_1234(&hidden, UID);
    pstrnl(&hidden, request->username);
    pstrnl(&hidden, request->password);
    if( !encrypt_block(&hidden, request->rsa) )
        return 0;

    /* The version is one byte, with 255 as the escape to a two-byte one. Builds
     * past 254 (LostCity's 274 and 289) cannot be written any other way, and
     * the length byte has to grow with it: a server reads exactly the count it
     * was promised. rs225 has no such escape, and needs none. */
    version = request->rev->client_version;
    version_bytes = version > 254 ? 3 : 1;
    RSCache_BufferInit(&block, out, LOGIN_LC_WRITTEN_MAX);
    p1(&block, opcode_of(request));
    p1(&block, hidden.position + CHECKSUMS * 4 + version_bytes + 1);
    if( version_bytes == 3 )
    {
        p1(&block, 255);
        p2_12(&block, version);
    }
    else
        p1(&block, version);
    p1(&block, request->lowmem ? 1 : 0);
    for( int i = 0; i < CHECKSUMS; i++ )
        p4_1234(&block, request->rev->jag_checksum[i]);
    pdata(&block, hidden.data, hidden.position);
    return (int)block.position;
}

/* --- what the server answers --------------------------------------------- */

/* A byte that is not a yes: what the client does about it. */
static struct LoginLcAnswer
read_refusal(
    int code,
    int used)
{
    enum LoginLcAnswerKind const kind = code == ANSWER_TRY_AGAIN ? LOGIN_LC_ANSWER_TRY_AGAIN
                                        : code == ANSWER_HOP     ? LOGIN_LC_ANSWER_HOP
                                                                 : LOGIN_LC_ANSWER_REFUSED;

    return (struct LoginLcAnswer){ .kind = kind, .used = used, .code = code };
}

struct LoginLcAnswer
login_lc_read_hello_answer(
    uint8_t const* bytes,
    int count)
{
    int code;

    if( count < HELLO_ANSWER_BYTES )
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_NEEDS_MORE };
    assert(bytes);
    code = bytes[HELLO_ANSWER_BYTES - 1];
    if( code != 0 )
        return read_refusal(code, HELLO_ANSWER_BYTES);
    return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_GO_ON, .used = HELLO_ANSWER_BYTES };
}

struct LoginLcAnswer
login_lc_read_server_seed(
    uint8_t const* bytes,
    int count)
{
    struct LoginLcAnswer answer = { .kind = LOGIN_LC_ANSWER_NEEDS_MORE };

    if( count < SERVER_SEED_BYTES )
        return answer;
    assert(bytes);
    answer.kind = LOGIN_LC_ANSWER_SERVER_SEED;
    answer.used = SERVER_SEED_BYTES;
    for( int i = 0; i < SERVER_SEED_BYTES; i++ )
        answer.server_seed = answer.server_seed << 8 | bytes[i];
    return answer;
}

struct LoginLcAnswer
login_lc_read_answer(
    uint8_t const* bytes,
    int count)
{
    if( count < 1 )
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_NEEDS_MORE };
    assert(bytes);
    /* No tail: the server hands a session back and restates nothing. It counts
     * after a new login's request too, as in the client (`response === 15`): a
     * server that says so has decided that the character is in the world. */
    if( bytes[0] == ANSWER_RECONNECT_OK )
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_RECONNECT_OK,
                                       .used = 1,
                                       .code = bytes[0] };
    if( bytes[0] != ANSWER_OK )
        return read_refusal(bytes[0], 1);
    /* 2, the staff level, and whether the mouse is tracked, which nobody here
     * does (LostCity World.ts). */
    if( count < OK_BYTES )
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_NEEDS_MORE };
    return (struct LoginLcAnswer){
        .kind = LOGIN_LC_ANSWER_OK, .used = OK_BYTES, .code = bytes[0], .staff_mod_level = bytes[1]
    };
}

struct LoginLcAnswer
login_lc225_read_answer(
    uint8_t const* bytes,
    int count)
{
    int code;

    if( count < 1 )
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_NEEDS_MORE };
    assert(bytes);
    code = bytes[0];
    if( code == ANSWER_OK || code == ANSWER_OK_STAFF )
        /* 18 is the staff flag (client.rights); the level itself is not on this
         * wire. */
        return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_OK,
                                       .used = 1,
                                       .code = code,
                                       .staff_mod_level = code == ANSWER_OK_STAFF ? 1 : 0 };
    if( code == ANSWER_RECONNECT_OK )
        return (
            struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_RECONNECT_OK, .used = 1, .code = code };
    if( code == ANSWER_TRY_AGAIN )
        return read_refusal(code, 1);
    return (struct LoginLcAnswer){ .kind = LOGIN_LC_ANSWER_REFUSED, .used = 1, .code = code };
}

int
login_lc_read_hop_seconds(
    uint8_t const* bytes,
    int count)
{
    if( count < 1 )
        return -1;
    assert(bytes);
    /* The client counts from the byte down to 0, a second each. */
    return bytes[0] + 1;
}
