#include "login_lc.h"
#include "mem/torirs_mem.h"

#include "net/jbase37.h"

#include <assert.h>
#include <rsbuffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"
#include "net/system_random.h"

static int
rsbuf_rsaenc(
    struct RSCache_Buffer* buffer,
    const struct rsa* rsa)
{
    if( buffer->size < 3 || buffer->position <= 0 )
        return -1;
    int8_t* temp = ToriMem_Alloc(ToriMem_Net(), buffer->position);
    memcpy(temp, buffer->data, buffer->position);

    int enclen = rsa_crypt(
        (struct rsa*)rsa, temp, buffer->position, buffer->data + 1, buffer->size - 2);
    ToriMem_Free(ToriMem_Net(), temp);

    if( enclen <= 0 || enclen > 254 )
        return -1;
    /* This wire uses Java BigInteger.toByteArray, a signed two's-complement
     * representation. rsa_crypt returns an unsigned magnitude. LostCity's
     * Packet.rsadec interprets an unprefixed high bit as a NEGATIVE cipher,
     * decrypts another number, then returns the misleading out-of-date reply.
     * Keep this encoding here: other login protocols use unsigned blocks. */
    if( buffer->data[1] & 0x80 )
    {
        memmove(buffer->data + 2, buffer->data + 1, (size_t)enclen);
        buffer->data[1] = 0;
        enclen++;
    }

    buffer->data[0] = enclen;
    buffer->position = enclen + 1;

    return enclen;
}

static void
default_seed_fn(
    void* user,
    int32_t* seed)
{
    uint32_t drawn[2];

    (void)user;
    SystemRandom_FillBytes(drawn, sizeof(drawn));
    seed[0] = (int32_t)(drawn[0] % 99999999);
    seed[1] = (int32_t)(drawn[1] % 99999999);
    /* seed[2] and seed[3] come from the server seed. */
}

struct LoginProto*
loginproto_new(
    struct Isaac* random_in,
    struct Isaac* random_out,
    struct rsa const* rsa,
    struct GameProtoRevTable const* rev,
    char const* username,
    char const* password)
{
    struct LoginProto* loginproto = ToriMem_Alloc(ToriMem_Net(), sizeof(struct LoginProto));
    assert(rev);
    memset(loginproto, 0, sizeof(struct LoginProto));

    loginproto->random_in = random_in;
    loginproto->random_out = random_out;
    memcpy(&loginproto->rsa, rsa, sizeof(struct rsa));
    loginproto->rev = rev;

    loginproto->out = ringbuf_new(512);
    loginproto->in = ringbuf_new(8192);

    loginproto->username = username;
    loginproto->password = password;

    loginproto->seed_fn = default_seed_fn;
    loginproto->seed_user = NULL;

    loginproto->state = LOGINPROTO_SEND_CONNECT;
    loginproto->reply_code = -1;
    return loginproto;
}

void
loginproto_set_seed_fn(
    struct LoginProto* loginproto,
    loginproto_seed_fn seed_fn,
    void* user)
{
    assert(loginproto);
    loginproto->seed_fn = seed_fn ? seed_fn : default_seed_fn;
    loginproto->seed_user = user;
}

void
loginproto_set_low_memory(
    struct LoginProto* loginproto,
    int low_memory)
{
    assert(loginproto);
    loginproto->low_memory = low_memory != 0;
}

void
loginproto_set_reconnect(
    struct LoginProto* loginproto,
    int reconnect)
{
    assert(loginproto);
    loginproto->reconnect = reconnect;
}

void
loginproto_free(struct LoginProto* loginproto)
{
    if( !loginproto )
        return;
    if( loginproto->out )
    {
        ringbuf_free(loginproto->out);
        loginproto->out = NULL;
    }
    if( loginproto->in )
    {
        ringbuf_free(loginproto->in);
        loginproto->in = NULL;
    }
    ToriMem_Free(ToriMem_Net(), loginproto);
}

int
loginproto_recv(
    struct LoginProto* loginproto,
    uint8_t* data,
    int size)
{
    if( size <= 0 )
        return 0;
    assert(loginproto);
    assert(data);

    {
        int to_read_cnt = loginproto->await_recv_cnt > size ? size : loginproto->await_recv_cnt;
        ringbuf_write(loginproto->in, data, to_read_cnt);
        loginproto->await_recv_cnt -= to_read_cnt;
        return to_read_cnt;
    }
}

int
loginproto_send(
    struct LoginProto* loginproto,
    uint8_t* out,
    int out_size)
{
    assert(out_size >= 0);
    assert((size_t)out_size >= ringbuf_avail(loginproto->out));
    return ringbuf_read(loginproto->out, out, out_size);
}

enum
{
    LOGINPROTO_OP_GAMELOGIN = 16,
    LOGINPROTO_OP_GAMERECONNECT = 18,
};

/*
 * The first byte of the login block, which is the whole of what separates a
 * reconnect from a fresh login on the wire at every revision this machine
 * drives: LostCity's client writes `reconnect ? 18 : 16` and then the same
 * bytes either way (Client-TS Client.ts login()), and its server reads the
 * block with one decoder and branches on the opcode to decide whether the
 * character it already has is handed back or logged in from a save.
 *
 * Announcing it is therefore free where the revision has it, and not free
 * where it doesn't -- a server that does not know opcode 18 drops the
 * connection on the first byte, which presents as "the reconnect never
 * connected" rather than as a rejected login. So the table decides.
 */
static int
login_opcode(struct LoginProto* loginproto)
{
    if( !loginproto->reconnect )
        return LOGINPROTO_OP_GAMELOGIN;

    /*
     * The seed flavour is not this machine's block to write: it replaces the
     * authentication section wholesale, and a revision that wants it brings a
     * login vtable that does (net/login/login_osrs.c). A table that selects it
     * and leaves `->login` NULL is a table bug, not a runtime state.
     */
    assert(loginproto->rev->reconnect_kind != NET_RECONNECT_SEED);

    if( loginproto->rev->reconnect_kind != NET_RECONNECT_CREDS )
    {
        TORIRS_LOG(
            "loginproto: %s has no reconnect handshake; re-establishing as a fresh login\n",
            loginproto->rev->name);
        return LOGINPROTO_OP_GAMELOGIN;
    }
    return LOGINPROTO_OP_GAMERECONNECT;
}

int
loginproto_poll(struct LoginProto* loginproto)
{
    struct RSCache_Buffer in;
    struct RSCache_Buffer out;
    struct RSCache_Buffer out_encrypted;

    if( ringbuf_used(loginproto->out) != 0 )
        return LOGINPROTO_AWAIT_SEND;

    switch( loginproto->state )
    {
    case LOGINPROTO_SEND_CONNECT:
    {
        RSCache_BufferInit(&out, loginproto->tempout, sizeof(loginproto->tempout));

        uint64_t username37 = strtobase37(loginproto->username);
        int login_server = (int)((username37 >> 16) & 0x1F);

        p1(&out, 14);
        p1(&out, login_server);

        ringbuf_write(loginproto->out, loginproto->tempout, out.position);

        loginproto->await_recv_cnt = 9 + 8;
        loginproto->state = LOGINPROTO_SEND_CREDENTIALS;
        return LOGINPROTO_AWAIT_RECV;
    }
    case LOGINPROTO_SEND_CREDENTIALS:
    {
        RSCache_BufferInit(&out, loginproto->tempout, sizeof(loginproto->tempout));
        RSCache_BufferInit(&in, loginproto->tempin, sizeof(loginproto->tempin));

        /* The server sends 9 bytes that don't matter, then the 8-byte seed. */
        if( ringbuf_used(loginproto->in) < 9 + 8 )
            return LOGINPROTO_AWAIT_RECV;

        ringbuf_read(loginproto->in, loginproto->tempin, 9 + 8);

        in.position = 9;
        uint64_t server_seed = g8_12345678(&in);

        loginproto->seed_fn(loginproto->seed_user, loginproto->seed);
        loginproto->seed[2] = (int32_t)(server_seed >> 32);
        loginproto->seed[3] = (int32_t)(server_seed & 0xFFFFFFFF);

        RSCache_BufferInit(
            &out_encrypted, loginproto->tempencrypt, sizeof(loginproto->tempencrypt));
        p1(&out_encrypted, 10);
        p4_1234(&out_encrypted, loginproto->seed[0]);
        p4_1234(&out_encrypted, loginproto->seed[1]);
        p4_1234(&out_encrypted, loginproto->seed[2]);
        p4_1234(&out_encrypted, loginproto->seed[3]);
        p4_1234(&out_encrypted, 1337); /* uid */
        pstrnl(&out_encrypted, loginproto->username);
        pstrnl(&out_encrypted, loginproto->password);

        if( rsbuf_rsaenc(&out_encrypted, &loginproto->rsa) < 0 )
        {
            loginproto->state = LOGINPROTO_ERROR;
            return -1;
        }

        {
            int encrypted_len = out_encrypted.position;
            int low_memory = loginproto->low_memory;
            RSCache_BufferInit(&out, loginproto->tempout, sizeof(loginproto->tempout));

            p1(&out, login_opcode(loginproto));

            /* The revision is one byte, with 255 as the escape to a two-byte
             * one. Builds past 254 (LostCity's 274 and 289 branches) cannot
             * be written any other way, and the length byte has to grow with
             * it -- a server reads exactly the count it was promised, so
             * getting this wrong desyncs the whole block rather than failing
             * the version check. */
            int rev_bytes = loginproto->rev->client_version > 254 ? 3 : 1;

            p1(&out, encrypted_len + 36 + rev_bytes + 1);
            if( rev_bytes == 3 )
            {
                p1(&out, 255);
                p2_12(&out, loginproto->rev->client_version);
            }
            else
            {
                p1(&out, loginproto->rev->client_version);
            }
            p1(&out, low_memory ? 1 : 0);

            for( int i = 0; i < 9; i++ )
                p4_1234(&out, loginproto->rev->jag_checksum[i]);

            pdata(&out, out_encrypted.data, encrypted_len);

            ringbuf_write(loginproto->out, loginproto->tempout, out.position);
        }

        isaac_seed(loginproto->random_out, (int*)loginproto->seed, 4);

        {
            int32_t seed_in[4];
            for( int i = 0; i < 4; i++ )
                seed_in[i] = loginproto->seed[i] + 50;
            isaac_seed(loginproto->random_in, (int*)seed_in, 4);
        }

        loginproto->state = LOGINPROTO_LOGIN_RESPONSE;
        loginproto->await_recv_cnt = 1;
        return LOGINPROTO_AWAIT_SEND;
    }
    case LOGINPROTO_LOGIN_RESPONSE:
    {
        RSCache_BufferInit(&in, loginproto->tempin, sizeof(loginproto->tempin));
        if( ringbuf_used(loginproto->in) < 1 )
            return LOGINPROTO_AWAIT_RECV;

        ringbuf_read(loginproto->in, in.data, 1);

        {
            int reply_byte = g1(&in);

            loginproto->await_recv_cnt = 0;
            if( reply_byte == 2 )
            {
                /* Success is 3 bytes total: 2, staffmodlevel, mouse-tracked
                 * flag (LostCity World.ts). Consume the tail before handing
                 * the stream over, or those 2 bytes desync the ISAAC-framed
                 * game stream. */
                loginproto->state = LOGINPROTO_LOGIN_SUCCESS_TAIL;
                loginproto->await_recv_cnt = 2;
                return LOGINPROTO_AWAIT_RECV;
            }
            if( reply_byte == 15 )
            {
                /*
                 * The reconnect verdict: a single byte, no tail, and no
                 * REBUILD_LOGIN behind it -- the server is handing back a
                 * session rather than opening one, so it restates neither the
                 * staff level nor the mouse-tracking flag that a `2` carries.
                 *
                 * Accepted on a fresh login too, because the reference does
                 * (Client-TS `response === 15`): a server that answers a 16
                 * with a 15 has decided the character is already in the world,
                 * and the stream that follows is a game stream either way.
                 */
                loginproto->state = LOGINPROTO_SUCCESS;
                return LOGINPROTO_SUCCESS;
            }
            /*
             * Reply 6 is the one worth spelling out. It means "client out of
             * date", but the server also uses it for an invalid RSA block.
             * Revision and jag checksums are not the only possible causes, so the
             * number alone names neither. All-zero checksums are the failure
             * that looks like a version problem and is not: an on-demand boot
             * fills them from the server's own `GET /crc`, so zeros mean that
             * fetch did not happen and the login was doomed before it was
             * sent.
             *
             * Non-zero is NOT proof of a revision mismatch, and saying so was
             * wrong: this server recomputes its nine checksums whenever it
             * repacks, so a repack between the /crc read and this login makes
             * them stale within one boot. Both causes reach here identically
             * and the client cannot tell them apart -- but they want opposite
             * responses, so the message names both and says which to rule out
             * first. A stale-checksum rejection clears on a retry; a revision
             * disagreement does not.
             */
            if( reply_byte == 6 )
            {
                int zero = 1;
                for( int i = 0; i < 9; i++ )
                    if( loginproto->rev->jag_checksum[i] != 0 )
                        zero = 0;
                TORIRS_ERR("loginproto: login rejected, reply=6 (client out of "
                    "date). Sent revision %d and %s. %s\n",
                    loginproto->rev->client_version,
                    zero ? "nine ZERO jag checksums"
                         : "nine non-zero jag checksums",
                    zero ? "The checksums were never fetched -- see the /crc "
                           "warning above; the server is unreachable or was "
                           "not serving when this client booted."
                         : "The checksums came from the server, so either the "
                           "revision disagrees -- check engine.revision in the "
                           "server's data/config/world.json -- or the server "
                           "repacked between that read and this login, which "
                           "makes them stale. LostCity also returns this reply "
                           "for an invalid RSA block; verify the login key.");
            }
            else
                TORIRS_ERR("loginproto: login rejected, reply=%d\n", reply_byte);
            /* The code the login screen needs: [login_reply:6] is what a
             * player is shown, and the prose above is what the log gets. */
            loginproto->reply_code = reply_byte;
            loginproto->state = LOGINPROTO_ERROR;
            return LOGINPROTO_AWAIT_RECV;
        }
    }
    case LOGINPROTO_LOGIN_SUCCESS_TAIL:
    {
        RSCache_BufferInit(&in, loginproto->tempin, sizeof(loginproto->tempin));
        if( ringbuf_used(loginproto->in) < 2 )
            return LOGINPROTO_AWAIT_RECV;
        ringbuf_read(loginproto->in, in.data, 2);
        loginproto->staffmodlevel = g1(&in);
        (void)g1(&in); /* mouse-tracked flag; tracking replies are stubbed */
        loginproto->await_recv_cnt = 0;
        loginproto->state = LOGINPROTO_SUCCESS;
        return LOGINPROTO_SUCCESS;
    }
    case LOGINPROTO_SUCCESS:
        return LOGINPROTO_SUCCESS;
    case LOGINPROTO_ERROR:
        return LOGINPROTO_ERROR;
    }

    return LOGINPROTO_ERROR;
}

/* ------------------------------------------------------------------------ */
/* The 225 handshake (login_lc.h): its own driver, through a login vtable.  */
/* ------------------------------------------------------------------------ */

#include "net/login/login_vtable.h"
#include "net/net.h"

enum LoginLc225State
{
    LOGIN_LC225_AWAIT_SEED = 0,
    LOGIN_LC225_AWAIT_REPLY,
    LOGIN_LC225_DONE,
    LOGIN_LC225_ERR,
};

/* The server seed, then the one reply byte: nothing this machine reads is
 * longer. */
#define LOGIN_LC225_SEED_BYTES 8

struct LoginLc225
{
    struct ToriRS_Network* net;
    enum LoginLc225State state;
    char username[64];
    char password[64];
    int32_t seed[4];
    int reply_code;

    uint8_t in[LOGIN_LC225_SEED_BYTES];
    int in_len;

    uint8_t out[512];
    int out_len;
    int out_off;
};

/* What the machine is waiting for, in bytes: the recv side takes no more,
 * because the byte after the reply is the game stream's first. */
static int
login_lc225_wanted(struct LoginLc225 const* h)
{
    if( h->state == LOGIN_LC225_AWAIT_SEED )
        return LOGIN_LC225_SEED_BYTES - h->in_len;
    if( h->state == LOGIN_LC225_AWAIT_REPLY )
        return 1 - h->in_len;
    return 0;
}

static void*
login_lc225_new(
    struct ToriRS_Network* net,
    char const* username,
    char const* password)
{
    struct LoginLc225* h;

    assert(net);
    assert(username);
    assert(password);
    h = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*h));
    assert(h);
    h->net = net;
    h->state = LOGIN_LC225_AWAIT_SEED;
    h->reply_code = -1;
    snprintf(h->username, sizeof(h->username), "%s", username);
    snprintf(h->password, sizeof(h->password), "%s", password);
    if( net->seed_fn )
        net->seed_fn(net->seed_user, h->seed);
    else
        default_seed_fn(NULL, h->seed);
    return h;
}

/* The block, written once the seed is in (client.login(), 225). */
static int
login_lc225_build(struct LoginLc225* h)
{
    struct GameProtoRevTable const* rev = h->net->rev;
    struct RSCache_Buffer in;
    struct RSCache_Buffer enc;
    struct RSCache_Buffer out;
    uint8_t encbuf[512];
    uint64_t server_seed;
    int32_t seed_in[4];

    RSCache_BufferInit(&in, h->in, sizeof(h->in));
    server_seed = g8_12345678(&in);
    h->seed[2] = (int32_t)(server_seed >> 32);
    h->seed[3] = (int32_t)(server_seed & 0xFFFFFFFF);

    RSCache_BufferInit(&enc, encbuf, sizeof(encbuf));
    p1(&enc, 10);
    for( int i = 0; i < 4; i++ )
        p4_1234(&enc, h->seed[i]);
    p4_1234(&enc, 1337); /* uid */
    pstrnl(&enc, h->username);
    pstrnl(&enc, h->password);
    if( rsbuf_rsaenc(&enc, &h->net->rsa) < 0 )
        return 0;

    RSCache_BufferInit(&out, h->out, sizeof(h->out));
    p1(&out, h->net->reconnect && rev->reconnect_kind == NET_RECONNECT_CREDS
                 ? LOGINPROTO_OP_GAMERECONNECT
                 : LOGINPROTO_OP_GAMELOGIN);
    /* One version byte: 225 has no escape form. */
    assert(rev->client_version > 0);
    assert(rev->client_version <= 254);
    p1(&out, enc.position + 36 + 1 + 1);
    p1(&out, rev->client_version);
    p1(&out, h->net->lowmem ? 1 : 0); /* client.login: p1(lowMemory ? 1 : 0) */
    for( int i = 0; i < 9; i++ )
        p4_1234(&out, rev->jag_checksum[i]);
    pdata(&out, enc.data, enc.position);
    h->out_len = out.position;
    h->out_off = 0;

    isaac_seed(h->net->random_out, (int*)h->seed, 4);
    for( int i = 0; i < 4; i++ )
        seed_in[i] = h->seed[i] + 50;
    isaac_seed(h->net->random_in, (int*)seed_in, 4);
    return 1;
}

static int
login_lc225_recv(
    void* handle,
    uint8_t const* data,
    int size)
{
    struct LoginLc225* h = handle;
    int take;

    assert(h);
    if( size <= 0 )
        return 0;
    assert(data);
    take = login_lc225_wanted(h);
    if( take > size )
        take = size;
    if( take <= 0 )
        return 0;
    memcpy(h->in + h->in_len, data, (size_t)take);
    h->in_len += take;
    return take;
}

static int
login_lc225_send(
    void* handle,
    uint8_t* out,
    int out_size)
{
    struct LoginLc225* h = handle;
    int avail;

    assert(h);
    assert(out);
    avail = h->out_len - h->out_off;
    if( avail <= 0 )
        return 0;
    if( avail > out_size )
        avail = out_size;
    memcpy(out, h->out + h->out_off, (size_t)avail);
    h->out_off += avail;
    if( h->out_off >= h->out_len )
        h->out_len = h->out_off = 0;
    return avail;
}

static int
login_lc225_poll(void* handle)
{
    struct LoginLc225* h = handle;
    int reply;

    assert(h);
    if( h->state == LOGIN_LC225_AWAIT_SEED )
    {
        if( h->in_len < LOGIN_LC225_SEED_BYTES )
            return LOGINPROTO_AWAIT_RECV;
        if( !login_lc225_build(h) )
        {
            TORIRS_ERR("loginproto: 225 login block did not encrypt\n");
            h->state = LOGIN_LC225_ERR;
            return LOGINPROTO_ERROR;
        }
        h->in_len = 0;
        h->state = LOGIN_LC225_AWAIT_REPLY;
        return LOGINPROTO_AWAIT_SEND;
    }
    if( h->state == LOGIN_LC225_AWAIT_REPLY )
    {
        if( h->in_len < 1 )
            return LOGINPROTO_AWAIT_RECV;
        reply = h->in[0];
        if( reply == 2 || reply == 18 )
        {
            /* 18 is the staff flag (client.rights); the level itself is not
             * on this wire. */
            h->net->staff_mod_level = reply == 18 ? 1 : 0;
            h->state = LOGIN_LC225_DONE;
            return LOGINPROTO_SUCCESS;
        }
        /* The session goes on (client.login, `== 15`): nothing is restated. */
        if( reply == 15 )
        {
            h->state = LOGIN_LC225_DONE;
            return LOGINPROTO_SUCCESS;
        }
        TORIRS_ERR("loginproto: login rejected, reply=%d\n", reply);
        h->reply_code = reply;
        h->state = LOGIN_LC225_ERR;
        return LOGINPROTO_ERROR;
    }
    if( h->state == LOGIN_LC225_DONE )
        return LOGINPROTO_SUCCESS;
    return LOGINPROTO_ERROR;
}

static int
login_lc225_reply_code(void* handle)
{
    struct LoginLc225* h = handle;

    assert(h);
    return h->reply_code;
}

static void
login_lc225_free(void* handle)
{
    ToriMem_Free(ToriMem_Net(), handle);
}

struct NetLoginVTable const g_login_lc225_vtable = {
    .new_ = login_lc225_new,
    .recv = login_lc225_recv,
    .send = login_lc225_send,
    .poll = login_lc225_poll,
    .reply_code = login_lc225_reply_code,
    .free_ = login_lc225_free,
};
