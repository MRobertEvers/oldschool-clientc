#ifndef CP_ORGANIZE_H
#define CP_ORGANIZE_H

#include "cachepack.h"

/*
 * `cachepack organize`: a revision's records moved to their homes, whole
 * (docs/ORGANIZE.md).
 *
 *   cachepack organize <pack revconfig> --resolved <resolved.tsv>
 *                      --missed=standard|keep [--dry-run <dir>] [--report <dir>]
 *                      [--scripts-dir <dir>]   (where sscompile wrote the world's
 *                                               scripts.pack, as torirspack's)
 *
 * The world is opened as its build opens it (cp_rev_open: its lists, its
 * registers, its parked contradictions), and each config type's records are
 * merged as the build merges them, from the files of the world's lists that
 * are its REVISION's (configs/<rev>/, server/scripts/<rev>/); a world's own
 * files are not touched (the world keeps naming them). Each merged record is
 * then written WHOLE to the home tools/organize_apply.py resolved for it:
 *
 *   - a home file under server/scripts/<rev>/: the merged lines in merged order,
 *     every client key (`key=default` where the record does not state it) and
 *     every server field; the comments attached to the record or its keys in
 *     any source file, each once (cp_organize.c says how they attach); a new
 *     file starts with a one-line header saying what it holds;
 *   - `_unpack` (server/scripts/<rev>/_unpack/all.<type>): the record's dump
 *     block, the bytes `cachepack unpack` writes (cp_unpack_dump_block), and
 *     only when that block says what the merged record says: one that carries
 *     data the dump does not is an error naming it (it needs a home);
 *   - a parked contradiction (`[sources] client_keys`): the home block holds
 *     the cache's value and `<home>.parked.<type>` the server's, as today's
 *     server section held it over the export.
 *
 * A record with a server field the table states but the record leaves unstated
 * (`key=default`, or no line) is MISSED: `--missed=standard` writes the
 * table's value, `--missed=keep` writes today's lines (absent fields and all)
 * and lists it as an exception, `--missed=effective --effective <tsv>` writes
 * the value the engine EFFECTIVELY has for it today, as
 * `tools/organize_apply.py effective` spelled it from the behaviour checker's
 * dump of the world's build (a missed field the table has no line for is an
 * error). Without the switch the command refuses.
 *
 * Every non-blank line of every revision file is written to a home or reported
 * (`organize.lines.tsv`: file:line, why); a revision file left with no record
 * is deleted (listed in `organize.deleted`); the world's `<type>.packsources`
 * are rewritten to its own files plus the revision's homes, parked files and
 * dump. Idempotent: a second run on its own output changes nothing.
 *
 * `--dry-run <dir>` writes every file it would write under `<dir>/tree/` (the
 * same paths from the content root), the deleted list and the reports into
 * `<dir>`, and touches nothing else.
 */

enum CP_OrganizeMissed
{
    CP_ORGANIZE_MISSED_UNSET = 0,
    CP_ORGANIZE_MISSED_STANDARD,
    CP_ORGANIZE_MISSED_KEEP,
    CP_ORGANIZE_MISSED_EFFECTIVE,
};

struct CP_OrganizeOptions
{
    const char* resolved;
    enum CP_OrganizeMissed missed;
    /** `--effective <tsv>` (required by --missed=effective): `type name field
     *  line why` rows, `field` a table key (`facing`, `param:attack_anim`),
     *  `line` a whole `key=value` line; several rows for one field are its
     *  lines in order (`levelrequire1=`, `levelrequire2=`). */
    const char* effective;
    /** NULL: write into the content tree. */
    const char* dry_run;
    /** Where the reports go (the dry-run folder when NULL). */
    const char* report;
    /** `--allow-unpack`: a record whose home is `_unpack` is written to the
     *  revision's dump (work in progress on a new revision's mapping). Without
     *  it such a record is an error: the dump is the cache's raw dump, which git
     *  does not keep (docs/UNPACK.md), so no committed record may live there;
     *  and a record the fallback homed only for absent fields goes to that
     *  home even when its block says what the dump says. */
    int allow_unpack;
};

/** Organize the open world (cp_rev_open). 1 when every record found its home
 *  and every line was written or reported; 0 otherwise (the reports say why;
 *  a real run writes nothing then). */
int
cp_organize_run(
    struct CP_Ctx* ctx,
    const struct CP_OrganizeOptions* opts);

/*
 * `pack/<rev>/client.crcs`: a labelled revision's client config index as the
 * cache stored it, written by `cachepack unpack <rev> <cache>`: per group of
 * index 2, the crc32 of its stored container and, for a config type's group,
 * the record ids it holds.
 *
 *   group=<id> crc=<8 hex> [ids=<a>-<b>,<c>,...]
 *
 * The build of the revision itself checks its packed config groups against
 * the crcs (cp_client_crcs_check); an organized type's pure client takes its
 * revision records from the ids (a revision home holds the server's own
 * records too, and an exact build opens no cache to ask).
 */

/** Write pack/<rev>/client.crcs from the open cache (ctx->cache_dir). */
int
cp_client_crcs_write(struct CP_Ctx* ctx);

/** Does the revision's cache hold record `id` of `type_id`? 1 / 0, or -1 when
 *  the revision has no client.crcs (or no line for the type's group). */
int
cp_client_crcs_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id);

/** The labelled revision's own build (the world named for its revision):
 *  every config group of the packed client at `out_dir` against client.crcs.
 *  1 when equal (or when the revision has no client.crcs, or this world is
 *  not its revision); 0 naming each group that differs. */
int
cp_client_crcs_check(
    struct CP_Ctx* ctx,
    const char* out_dir);

/** The labelled revision's own cache, where cp_client_crcs_check reads a
 *  refused group back to name the records and keys that differ (torirspack
 *  build --official DIR). NULL or "": it names the group alone. */
void
cp_client_crcs_official(const char* cache_dir);

/** The last refusal cp_client_crcs_check printed, as one sentence ("refused:
 *  osrs243 is a labelled revision ... make this change in a world"), or "":
 *  what a caller that cannot show the build's lines says instead (the build
 *  service's answer). Cleared by cp_client_crcs_refusal_clear. */
const char*
cp_client_crcs_refusal(void);

void
cp_client_crcs_refusal_clear(void);

/** Forget what cp_client_crcs_has loaded (cp_rev_close). */
void
cp_client_crcs_drop(void);

#endif
