#ifndef SRC_NET_LOGIN_LOGIN_OS1_H
#define SRC_NET_LOGIN_LOGIN_OS1_H

/*
 * The login driver of Old School's launch build (osrs1, Feb 2013), read off
 * its client (LostCity's refactor, jagex3/client/Client.java loginPoll):
 *
 *   -> p1(14)                                   INIT_GAME_CONNECTION
 *   <- 1 byte: 0 to go on, anything else is a refusal code
 *   -> p1(16 | 18) p2(len)                      GAMELOGIN / GAMERECONNECT
 *        p4(1)                                  the revision
 *        p2(rsalen) RSA[ p1(10) 4x p4(seed) p8(0) pjstr(password) ]
 *        XTEA(seed)[ pjstr(username) p1(lowmem) 24 bytes uid
 *                    16x p4(archive crc, archives 0..15) ]
 *   <- 1 byte reply: 2 ok, 15 reconnected, 21 hop (one more byte: the
 *        wait), 23 retry, anything else a refusal
 *   <- (2 only) p1 staffmodlevel p1 playermod p2 local slot p1 members
 *
 * There is no server seed: the four ISAAC words are the client's alone
 * (out = seed, in = seed + 50). The RSA block is Java BigInteger.toByteArray,
 * signed, so a cipher whose top bit is set goes out with a 0 byte in front.
 * The first game packet after the tail is an ordinary frame (REBUILD_NORMAL).
 */

#include "login_vtable.h"

#define LOGIN_OS1_OP_INIT 14
#define LOGIN_OS1_OP_GAMELOGIN 16
#define LOGIN_OS1_OP_GAMERECONNECT 18
#define LOGIN_OS1_RSA_MAGIC 10
#define LOGIN_OS1_ARCHIVE_COUNT 16
#define LOGIN_OS1_UID_BYTES 24

#define LOGIN_OS1_REPLY_OK 2
#define LOGIN_OS1_REPLY_RECONNECTED 15
#define LOGIN_OS1_REPLY_HOP 21
#define LOGIN_OS1_REPLY_RETRY 23

extern struct NetLoginVTable const g_login_os1_vtable;

#endif
