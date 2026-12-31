#ifndef SRC_NET_POW_SHA256_H
#define SRC_NET_POW_SHA256_H

/*
 * Revision-239 login proof of work.
 *
 * The server may answer GAMELOGIN with PROOF_OF_WORK (opcode 69) instead of a
 * verdict:
 *
 *   p1  challenge type   (0 = SHA-256; the only one that exists)
 *   p1  version          (only 1 is supported)
 *   p1  difficulty       (leading zero BITS required; live OldSchool uses 18)
 *   pjstr salt
 *
 * The client must find a 64-bit `result` such that
 *
 *   sha256( hex(version) + hex(difficulty) + salt + hex(result) )
 *
 * has at least `difficulty` leading zero bits, and reply with POW_REPLY
 * (opcode 19, p8 result). Difficulty is in bits, so each step doubles the
 * expected work: 18 is about 260k hashes, 24 would be about 17 million. The salt
 * is of any length: OldSchool's is about a thousand characters (RSProt's
 * DefaultSha256ChallengeGenerator: the time, the world and 495 random bytes in
 * hex), and one character less is another hash.
 *
 * `hex` here is Java's Integer.toHexString / Long.toHexString: lowercase, no
 * leading zeros, and — the part that is easy to get wrong — no "0x" and no
 * sign extension, so a negative long prints as its unsigned 64-bit hex.
 * Searching from 0 upward keeps every candidate positive and side-steps that.
 */

#include "sha256.h"

#include <stddef.h>
#include <stdint.h>

/** True when `result` solves the challenge. */
int
pow_sha256_verify(
    int version,
    int difficulty,
    char const* salt,
    uint64_t result);

/**
 * A search for a solution that can stop and go on, for a caller with a picture
 * to show meanwhile: the candidates 0, 1, 2, ... in order, some at a time.
 * Plain data: it may be copied, and there is nothing to free.
 */
struct pow_sha256_search
{
    /** After hex(version) + hex(difficulty) + salt, which is the same for every
     *  candidate: only what is behind it is hashed for each. OldSchool's salt is
     *  a thousand characters, 15 of the 16 blocks. */
    struct sha256_ctx begun;
    int difficulty;
    /** The candidate that is tried next: so many have been tried. */
    uint64_t next;
};

/** The salt need not end with a zero, and may be of any length. */
void
pow_sha256_search_begin(
    struct pow_sha256_search* search,
    int version,
    int difficulty,
    char const* salt,
    size_t salt_len);

/** Tries the next `count` candidates. Returns 1 and writes `*out_result` when
 *  one of them solves the challenge, 0 when none does. */
int
pow_sha256_search_try(
    struct pow_sha256_search* search,
    uint64_t count,
    uint64_t* out_result);

/**
 * The whole search in one go.
 *
 * `max_attempts` bounds the search so a difficulty nobody expected cannot hang
 * the login thread forever; 0 means "no bound". Returns 1 and writes
 * `*out_result` on success, 0 when the bound was hit first.
 */
int
pow_sha256_solve(
    int version,
    int difficulty,
    char const* salt,
    uint64_t max_attempts,
    uint64_t* out_result);

#endif
