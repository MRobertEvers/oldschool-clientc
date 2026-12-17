#ifndef SRC_NET_LOGIN_LOGIN_OSRS_BLOCK_H
#define SRC_NET_LOGIN_LOGIN_OSRS_BLOCK_H

/*
 * The OSRS GAMELOGIN block, stated once for both ends: the same at every
 * revision past 232's serverVersion field (RSProx's ClientLoginHandler); the
 * version written is the revision's. The archive-CRC block's order is
 * per revision (osrs_login_crc_layout, below); the server reads it when its
 * server revconfig turns the check on.
 *
 * The client driver (src/net/login/login_osrs.c) writes it and the server
 * (src/torirsserver/torirs_server_session.c) reads it, and they must agree byte for
 * byte or the ISAAC seeds come out wrong and every packet after the handshake
 * is noise. Stating the layout here rather than twice in prose is the whole
 * point of the file: the transcription source is RSProt's LoginBlockDecoder
 * (osrs-239-shared/.../loginprot/incoming/codec/shared/LoginBlockDecoder.kt),
 * and there is exactly one copy of it.
 *
 * WIRE
 *
 *   p1   opcode 16 (GAMELOGIN)          -- 18 is GAMERECONNECT, not built here
 *   p2   payload length
 *   --- header, plaintext -----------------------------------------------
 *   p4   version            must equal 239 or the server answers CLIENT_OUT_OF_DATE
 *   p4   subVersion         TORIRS_CONTROL_LOGIN_SUBVERSION ("TORI") from our
 *                           client: it may be sent control frames
 *                           (src/net/torirs_control.h); a stock client never
 *                           writes that value
 *   p4   serverVersion      NEW at 237; absent from the 230 block
 *   p1   clientType         rsprot LoginClientType: 1 desktop, 2 android,
 *                           3 ios, 4/5/10 enhanced windows/mac/linux,
 *                           7/8 enhanced android/ios (the client writes the
 *                           clienttype the cache scripts are told)
 *   p1   platformType       rsprot LoginPlatformType: 0 default, 1 steam,
 *                           2 android, 3 apple, 5 jagex
 *   p1   externalAuthType
 *   --- RSA envelope ----------------------------------------------------
 *   p2   rsaSize
 *   [rsaSize] RSA(e,n) over:
 *        p1   encryptionCheck == 1   (a wrong RSA key shows up here and only here)
 *        p4x4 seed[4]                ISAAC seeds
 *        p8   sessionId              echoed from INIT_GAME_CONNECTION
 *        p1   otpType   0 token / 1 remember / 2 none / 3 forget
 *        p4   otp payload (identity for 0, key+pad for 1 and 3, skipped for 2)
 *        p1   authType  0 password / 2 token
 *        pjstr password (or token)
 *   --- XTEA body, key = seed[4], to the end of the payload --------------
 *        pjstr username
 *        pjstr revision    } THE TORIRS AGREEMENT, only when subVersion is
 *        pjstr pack        } ours (below); a stock block goes straight on
 *        p1   packedClientSettings   bit0 lowDetail, bit1 resizable
 *        p2   width
 *        p2   height
 *        [24] uuid
 *        pjstr siteSettings
 *        p4   affiliate
 *        p1   deepLinkCount, then p4 * count
 *        HostPlatformStats            (see below -- ~30 fields, mostly zeroable)
 *        p1   secondClientType        need not equal the header's since 237
 *        p4   reflectionCheckerConst
 *        23 archive CRCs, in a scrambled order and four byte orders
 *
 * THE CRC BLOCK is the part worth stating explicitly, because it is the one
 * place where "looks right" and "is right" diverge silently. The 23 CRCs are
 * NOT written in index order and NOT all big-endian. Each entry is one of four byte orders, named
 * here for RSProt's accessors (rsprot_buf.h spells the same bytes by position):
 *
 *   g4      B3 B2 B1 B0   (big endian)        rsprot_g4_1234
 *   g4Alt1  B0 B1 B2 B3   (little endian)     rsprot_g4_4321
 *   g4Alt2  B1 B0 B3 B2                       rsprot_g4_3412
 *   g4Alt3  B2 B3 B0 B1                       rsprot_g4_2143
 *
 * (B3 is the most significant byte.) An entry is the CRC-32 of one index's
 * reference-table container as the master index (255/255) states it; the
 * client writes it from the cache it runs from. The slot that carried index
 * 16 carries a literal 0: OldSchool has no index 16 (and this client always
 * wrote 0 there).
 *
 * The CRCs are the LAST 4 * count bytes of the XTEA body (login_osrs.c
 * encrypts the body right after them), so a reader finds them from the end
 * without walking the variable-length host platform stats before them.
 *
 * ONE layout, 239's (RSProt 239's LoginBlockDecoder.decodeCrc), is written
 * and read at every revision this tree speaks. Jagex's own clients permute
 * the block differently from revision to revision; this block is only ever
 * exchanged between this tree's client and this tree's server, and keeping
 * 239's order everywhere keeps every revision's login bytes what they were
 * before the server read them. A server that must read a Jagex client's block
 * needs that revision's permutation here first.
 *
 * THE TORIRS AGREEMENT is two names our client states after the username,
 * and only in a block whose subVersion is TORIRS_CONTROL_LOGIN_SUBVERSION or
 * _FRESH: the revision it speaks (`osrs243`, or `osrs243_<set>` when it read
 * its cache with wide ids) and the pack revconfig its cache was built from
 * (the stamp's name, or OSRS_LOGIN_PACK_NONE for a cache no pack built). Each
 * is shorter than OSRS_LOGIN_AGREEMENT_NAME_MAX. A block without our
 * subVersion carries neither and is byte for byte a stock client's. The server
 * compares both names with its own wire and stamp, always (a world booted
 * from no server cache has no stamp, and compares the revision alone), and
 * answers a mismatch 6 ("game updated"); it refuses an unmarked block outright on a
 * world whose wire is a derived (wide-id) revision, which no stock client can
 * read (docs/PACK_REVCONFIG.md, "Agreement between client and server").
 *
 * Getting the layout wrong does not fail a login on a server that does not
 * check (the server revconfig's [login] check_crcs, off by default); on one
 * that does, it refuses every login with "game updated".
 */

#include <stdint.h>

/** Slots in the CRC block (OsrsLoginCrcLayout.count). */
#define OSRS_LOGIN_CRC_COUNT 23
/** The highest index a slot can name, plus one: the bound a decoder fills. */
#define OSRS_LOGIN_CRC_MAX 32
/** A slot that carries a literal 0, no index's CRC. */
#define OSRS_LOGIN_CRC_NO_INDEX 0xFF
#define OSRS_LOGIN_UUID_BYTES 24

/** The bound on each agreement name, terminator included: the writer
 *  asserts under it; a reader that finds no terminator inside it refuses. */
#define OSRS_LOGIN_AGREEMENT_NAME_MAX 64
/** The pack name a side states when its cache was not built by a pack
 *  revconfig (a Jagex cache, a stampless world). It is compared like any
 *  other name: it is not "anything goes". */
#define OSRS_LOGIN_PACK_NONE "none"
/** The subVersion of a block that is not ours: what ToriRS_Network writes when
 *  told to log in as a stock client (ToriRS_Network_SetLoginStock). */
#define OSRS_LOGIN_STOCK_SUBVERSION 1

/**
 * Read one agreement name at `*pos` of `body` (`len` bytes): a NUL-terminated
 * string of 1 .. OSRS_LOGIN_AGREEMENT_NAME_MAX - 1 bytes. Socket bytes are a
 * runtime state, so a name that is empty, over-long or runs off the end is a
 * 0 (the caller refuses the login), never an abort. On 1, `out` holds the
 * name and `*pos` is past its terminator.
 */
static inline int
osrs_login_agreement_name_read(
    const uint8_t* body,
    int len,
    int* pos,
    char out[OSRS_LOGIN_AGREEMENT_NAME_MAX])
{
    int n = 0;

    while( *pos + n < len && n < OSRS_LOGIN_AGREEMENT_NAME_MAX )
    {
        if( body[*pos + n] == 0 )
        {
            if( n == 0 )
                return 0;
            for( int i = 0; i < n; i++ )
                out[i] = (char)body[*pos + i];
            out[n] = '\0';
            *pos += n + 1;
            return 1;
        }
        n++;
    }
    return 0;
}

/** Byte orders used by the CRC block. Named for RSProt's accessors. */
enum OsrsLoginCrcOrder
{
    OSRS_LOGIN_CRC_BE = 0,   /* g4     */
    OSRS_LOGIN_CRC_LE = 1,   /* g4Alt1 */
    OSRS_LOGIN_CRC_ALT2 = 2, /* g4Alt2 */
    OSRS_LOGIN_CRC_ALT3 = 3, /* g4Alt3 */
};

/**
 * One slot of the CRC block in wire order: `.index` is which archive's CRC
 * it carries (OSRS_LOGIN_CRC_NO_INDEX: a literal 0) and `.order` how its
 * four bytes are arranged.
 */
struct OsrsLoginCrcSlot
{
    uint8_t index;
    uint8_t order;
};

/* RSProt 239 LoginBlockDecoder.decodeCrc: the order at every revision (above). */
static const struct OsrsLoginCrcSlot g_osrs_login_crc_order_239[OSRS_LOGIN_CRC_COUNT] = {
    { 18, OSRS_LOGIN_CRC_ALT2 }, { 19, OSRS_LOGIN_CRC_ALT2 }, { 22, OSRS_LOGIN_CRC_BE },
    { 12, OSRS_LOGIN_CRC_LE },   { 9, OSRS_LOGIN_CRC_LE },    { 1, OSRS_LOGIN_CRC_ALT2 },
    { 17, OSRS_LOGIN_CRC_ALT2 }, { OSRS_LOGIN_CRC_NO_INDEX, OSRS_LOGIN_CRC_ALT3 },
    { 7, OSRS_LOGIN_CRC_ALT3 },  { 13, OSRS_LOGIN_CRC_LE },   { 3, OSRS_LOGIN_CRC_BE },
    { 5, OSRS_LOGIN_CRC_ALT2 },  { 10, OSRS_LOGIN_CRC_ALT3 }, { 11, OSRS_LOGIN_CRC_BE },
    { 2, OSRS_LOGIN_CRC_ALT2 },  { 8, OSRS_LOGIN_CRC_LE },    { 0, OSRS_LOGIN_CRC_ALT3 },
    { 21, OSRS_LOGIN_CRC_BE },   { 4, OSRS_LOGIN_CRC_ALT3 },  { 20, OSRS_LOGIN_CRC_ALT2 },
    { 6, OSRS_LOGIN_CRC_LE },    { 14, OSRS_LOGIN_CRC_ALT3 }, { 15, OSRS_LOGIN_CRC_LE },
};

/** The CRC block: `count` slots in wire order. */
struct OsrsLoginCrcLayout
{
    /** Where the order was read from (see above). */
    const char* source;
    int count;
    const struct OsrsLoginCrcSlot* slots;
};

/** The CRC block a client of `revision` writes and a server of it reads:
 *  239's at every revision (see above). */
static inline struct OsrsLoginCrcLayout
osrs_login_crc_layout(int revision)
{
    struct OsrsLoginCrcLayout layout;

    (void)revision;
    layout.source = "RSProt 239 LoginBlockDecoder.decodeCrc";
    layout.slots = g_osrs_login_crc_order_239;
    layout.count = OSRS_LOGIN_CRC_COUNT;
    return layout;
}

/** Write `v` into `out[0..3]` in byte order `order`. */
static inline void
osrs_login_crc_put(
    uint8_t out[4],
    uint32_t v,
    int order)
{
    uint8_t const b3 = (uint8_t)(v >> 24), b2 = (uint8_t)(v >> 16);
    uint8_t const b1 = (uint8_t)(v >> 8), b0 = (uint8_t)v;

    if( order == OSRS_LOGIN_CRC_BE )
    {
        out[0] = b3; out[1] = b2; out[2] = b1; out[3] = b0;
    }
    else if( order == OSRS_LOGIN_CRC_LE )
    {
        out[0] = b0; out[1] = b1; out[2] = b2; out[3] = b3;
    }
    else if( order == OSRS_LOGIN_CRC_ALT2 )
    {
        out[0] = b1; out[1] = b0; out[2] = b3; out[3] = b2;
    }
    else
    {
        out[0] = b2; out[1] = b3; out[2] = b0; out[3] = b1;
    }
}

/** Read the value osrs_login_crc_put wrote. */
static inline uint32_t
osrs_login_crc_get(
    const uint8_t in[4],
    int order)
{
    if( order == OSRS_LOGIN_CRC_BE )
        return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
    if( order == OSRS_LOGIN_CRC_LE )
        return (uint32_t)in[3] << 24 | (uint32_t)in[2] << 16 | (uint32_t)in[1] << 8 | in[0];
    if( order == OSRS_LOGIN_CRC_ALT2 )
        return (uint32_t)in[2] << 24 | (uint32_t)in[3] << 16 | (uint32_t)in[0] << 8 | in[1];
    return (uint32_t)in[1] << 24 | (uint32_t)in[0] << 16 | (uint32_t)in[3] << 8 | in[2];
}

/**
 * Encode the CRC block of `layout` into `out` (4 * layout.count bytes):
 * slot i carries `crc[slot.index]` when `slot.index < crc_count`, else 0.
 */
static inline void
osrs_login_crc_encode(
    struct OsrsLoginCrcLayout layout,
    const uint32_t* crc,
    int crc_count,
    uint8_t* out)
{
    for( int i = 0; i < layout.count; i++ )
    {
        struct OsrsLoginCrcSlot slot = layout.slots[i];
        uint32_t v = slot.index != OSRS_LOGIN_CRC_NO_INDEX && slot.index < crc_count
                         ? crc[slot.index]
                         : 0u;

        osrs_login_crc_put(out + 4 * i, v, slot.order);
    }
}

/**
 * Decode a CRC block: `out[index]` for each slot that names an index (out
 * has OSRS_LOGIN_CRC_MAX entries, zeroed first); `present[index]` is set for
 * each index a slot carries.
 */
static inline void
osrs_login_crc_decode(
    struct OsrsLoginCrcLayout layout,
    const uint8_t* in,
    uint32_t out[OSRS_LOGIN_CRC_MAX],
    uint8_t present[OSRS_LOGIN_CRC_MAX])
{
    for( int i = 0; i < OSRS_LOGIN_CRC_MAX; i++ )
    {
        out[i] = 0;
        present[i] = 0;
    }
    for( int i = 0; i < layout.count; i++ )
    {
        struct OsrsLoginCrcSlot slot = layout.slots[i];

        if( slot.index == OSRS_LOGIN_CRC_NO_INDEX || slot.index >= OSRS_LOGIN_CRC_MAX )
            continue;
        out[slot.index] = osrs_login_crc_get(in + 4 * i, slot.order);
        present[slot.index] = 1;
    }
}

/** Everything the server learns from a login block. */
struct OsrsLoginBlock
{
    int32_t version;
    int32_t sub_version;
    int32_t server_version;
    int client_type;
    int platform_type;
    int external_auth_type;

    int32_t seed[4];
    uint64_t session_id;
    int auth_type;
    int otp_type;

    char username[64];
    char password[64];

    int low_detail;
    int resizable;
    int width;
    int height;
    uint8_t uuid[OSRS_LOGIN_UUID_BYTES];
    char site_settings[64];
    int32_t affiliate;
    int second_client_type;
    int32_t reflection_checker_const;
    uint32_t crc[OSRS_LOGIN_CRC_MAX];
};

/* Login prot opcodes (RSProt LoginClientProtId / LoginServerProtId). */
enum
{
    OSRS_LOGIN_INIT_GAME_CONNECTION = 14,
    OSRS_LOGIN_INIT_JS5REMOTE_CONNECTION = 15,
    OSRS_LOGIN_GAMELOGIN = 16,
    OSRS_LOGIN_GAMERECONNECT = 18,
    OSRS_LOGIN_POW_REPLY = 19,
    OSRS_LOGIN_REMAINING_BETA_ARCHIVE_HASHES = 32,
};

enum
{
    OSRS_LOGINRES_SUCCESSFUL = 0,
    OSRS_LOGINRES_OK = 2,
    OSRS_LOGINRES_INVALID_USER_OR_PASS = 3,
    /** "Your account is already logged in." */
    OSRS_LOGINRES_ALREADY_ONLINE = 5,
    OSRS_LOGINRES_CLIENT_OUT_OF_DATE = 6,
    /** "Unable to connect. Login server offline." */
    OSRS_LOGINRES_LOGIN_SERVER_OFFLINE = 8,
    OSRS_LOGINRES_BAD_SESSION_ID = 10,
    /* Var-short framed, and the payload is the player-info init block — the
     * one thing a re-established session cannot rebuild for itself, because
     * no REBUILD_LOGIN follows it (RSProt LoginServerProt.RECONNECT_OK). */
    OSRS_LOGINRES_RECONNECT_OK = 15,
    OSRS_LOGINRES_INVALID_LOGIN_PACKET = 22,
    OSRS_LOGINRES_LOGIN_FAIL_1 = 65,
    OSRS_LOGINRES_PROOF_OF_WORK = 69,
};

/* Authentication / OTP discriminators inside the RSA block. */
enum
{
    OSRS_LOGIN_OTP_TOKEN = 0,
    OSRS_LOGIN_OTP_REMEMBER = 1,
    OSRS_LOGIN_OTP_NONE = 2,
    OSRS_LOGIN_OTP_FORGET = 3,

    OSRS_LOGIN_AUTH_PASSWORD = 0,
    OSRS_LOGIN_AUTH_TOKEN = 2,
};

#endif
