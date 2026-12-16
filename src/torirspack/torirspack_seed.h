#ifndef TORIRSPACK_SEED_H
#define TORIRSPACK_SEED_H

/*
 * Who built a pair, and a pair a session may start from.
 *
 * THE BUILDER. Every `torirspack build` that keeps a state writes
 * `<state>.builder`: the hash of the torirspack executable that wrote it. A
 * build that follows another (--previous-*, docs/PACK_REVCONFIG.md "A build
 * that follows another") takes nothing from a pair another torirspack built:
 * a packer change can move the bytes a build writes, and a group taken whole
 * from the old pair would keep the old bytes. Only the ids are carried over
 * (they are the tree's, not the packer's).
 *
 * THE SEED. A session's first generation has no generation before it, and a
 * build from nothing is a minute. `torirspack build --seed` (the repository's
 * pure pairs: `make torirsserver-servcache`, `torirsserver-servcache-<world>`,
 * build/servcache/<name>) writes `<state>.seed` last: the builder, the pack
 * revconfig it built, and the size and content hash of every file of the pair
 * and its state. A session's first build (`torirspack submit --seed DIR`)
 * follows the seed as any build follows the one before -- each unit taken only
 * where what it read is the same (size, full-resolution mtime, the racy rule)
 * -- and only when TorirsPack_SeedCheck says the seed is whole: written by this
 * torirspack, of this pack revconfig, every file the bytes the seed file
 * states and no other file, and the seed file there at all (a build writing
 * the folder removes it first and writes it last). Anything else is a build
 * from nothing, which writes the same bytes. The seed is only read: a
 * following build hard-links out of it and aborts on any write under it
 * (cp_track_protect).
 */

#include <stddef.h>
#include <stdint.h>

/** The hash of this process's executable (computed once). 0 when it cannot
 *  be read: then nothing is ever followed (no two builders are "the same"). */
uint64_t
TorirsPack_BuilderId(void);

/** Write `<state>.builder` for this executable. 1 written. */
int
TorirsPack_BuilderWrite(const char* state_path);

/** Remove `<state>.builder` and `<state>.seed` (a build that writes this
 *  state begins: a build that dies leaves neither). */
void
TorirsPack_BuilderForget(const char* state_path);

/** 1 when `<state>.builder` names this executable; else 0 and `why`. */
int
TorirsPack_BuilderSame(
    const char* state_path,
    char* why,
    size_t why_size);

/** Write `<state>.seed`: the builder, `revconfig`, and every file under
 *  `client_dir` and `server_dir` and every `<state>*` file (the seed file
 *  aside), each with its size and content hash. Written last, after the pair
 *  and the state. 1 written. */
int
TorirsPack_SeedWrite(
    const char* state_path,
    const char* revconfig,
    const char* client_dir,
    const char* server_dir);

/** Is `dir` (client/, server/, pack.state and its companions) a seed a build
 *  of `revconfig` may follow? 1 yes; else 0 and `why` says what is not so. */
int
TorirsPack_SeedCheck(
    const char* dir,
    const char* revconfig,
    char* why,
    size_t why_size);

#endif
