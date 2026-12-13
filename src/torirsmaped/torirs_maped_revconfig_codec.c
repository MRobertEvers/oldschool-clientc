/*
 * Revconfig management's payloads (torirs_maped_revconfig.h), both
 * directions, and the reading of `git status` the Changes panel shows: the
 * client, the server and the tests agree by construction. Linked by the
 * client (MAPED_CLIENT_SRCS, maped/revconfig.mk) and compiled into every
 * binary that carries the server (torirs_maped.c includes it); no server
 * state here.
 */

#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_revconfig.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char* const k_group_names[TORIRSMAPED_RC_GROUP_COUNT] = {
    "maps", "spawns", "configs", "scripts", "pack", "other",
};

const char*
ToriRSMapEdRc_GroupName(uint32_t group)
{
    return group < TORIRSMAPED_RC_GROUP_COUNT ? k_group_names[group] : "?";
}

static int
rc_ends_with(
    const char* text,
    const char* tail)
{
    size_t const a = strlen(text);
    size_t const b = strlen(tail);
    return a >= b && strcmp(text + a - b, tail) == 0;
}

uint32_t
ToriRSMapEdRc_GroupOf(
    uint32_t repo,
    const char* path)
{
    assert(path);
    /* The repository's half is the client revconfig, which names the pack. */
    if( repo == TORIRSMAPED_RC_REPO_MAIN )
        return TORIRSMAPED_RC_GROUP_PACK;
    if( strncmp(path, "pack/", 5) == 0 )
        return TORIRSMAPED_RC_GROUP_PACK;
    {
        /* A folder's marker (.revision) is no record. */
        const char* base = strrchr(path, '/');
        if( (base ? base[1] : path[0]) == '.' )
            return TORIRSMAPED_RC_GROUP_OTHER;
    }
    if( strncmp(path, "maps/", 5) == 0 )
        return TORIRSMAPED_RC_GROUP_MAPS;
    if( rc_ends_with(path, ".spawn") )
        return TORIRSMAPED_RC_GROUP_SPAWNS;
    if( rc_ends_with(path, ".rs2") )
        return TORIRSMAPED_RC_GROUP_SCRIPTS;
    if( strncmp(path, "configs/", 8) == 0 || strncmp(path, "server/scripts/", 15) == 0 )
        return TORIRSMAPED_RC_GROUP_CONFIGS;
    return TORIRSMAPED_RC_GROUP_OTHER;
}

/** 1 when `path` starts with `<segment>/` where segment is exactly `world`. */
static int
rc_segment_is(
    const char* path,
    const char* world)
{
    size_t const n = strlen(world);
    return strncmp(path, world, n) == 0 && path[n] == '/';
}

int
ToriRSMapEdRc_PathIsWorlds(
    const char* path,
    const char* world)
{
    const char* slash;

    assert(path);
    assert(world);
    assert(world[0]);
    /* server/scripts/<world>/ and worldmap/<x>/<world>/: one level deeper
     * than every other kind's <kind>/<world>/. */
    if( strncmp(path, "server/scripts/", 15) == 0 )
        return rc_segment_is(path + 15, world);
    if( strncmp(path, "worldmap/", 9) == 0 )
    {
        slash = strchr(path + 9, '/');
        return slash && rc_segment_is(slash + 1, world);
    }
    slash = strchr(path, '/');
    return slash && slash != path && rc_segment_is(slash + 1, world);
}

/* ---- payloads ------------------------------------------------------------- */

void
ToriRSMapEdRc_PutName(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcName* name)
{
    assert(out);
    assert(name);
    ToriRSMapEd_PutU32(out, name->ok);
    ToriRSMapEd_PutString(out, name->name);
    ToriRSMapEd_PutString(out, name->reason);
}

int
ToriRSMapEdRc_GetName(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcName* out)
{
    struct ToriRSMapEdReader reader;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->ok = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->name, sizeof(out->name));
    ToriRSMapEd_GetString(&reader, out->reason, sizeof(out->reason));
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdRc_PutJobRequest(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcJobRequest* request)
{
    assert(out);
    assert(request);
    ToriRSMapEd_PutU32(out, request->op);
    ToriRSMapEd_PutString(out, request->name);
    ToriRSMapEd_PutString(out, request->base);
}

int
ToriRSMapEdRc_GetJobRequest(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcJobRequest* out)
{
    struct ToriRSMapEdReader reader;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->op = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->name, sizeof(out->name));
    ToriRSMapEd_GetString(&reader, out->base, sizeof(out->base));
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdRc_PutJob(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcJob* job)
{
    assert(out);
    assert(job);
    ToriRSMapEd_PutU32(out, job->id);
    ToriRSMapEd_PutU32(out, job->op);
    ToriRSMapEd_PutU32(out, job->state);
    ToriRSMapEd_PutU32(out, job->elapsed_ms);
    ToriRSMapEd_PutString(out, job->name);
    ToriRSMapEd_PutString(out, job->base);
    ToriRSMapEd_PutString(out, job->summary);
    ToriRSMapEd_PutString(out, job->tail);
}

int
ToriRSMapEdRc_GetJob(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcJob* out)
{
    struct ToriRSMapEdReader reader;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->id = ToriRSMapEd_GetU32(&reader);
    out->op = ToriRSMapEd_GetU32(&reader);
    out->state = ToriRSMapEd_GetU32(&reader);
    out->elapsed_ms = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->name, sizeof(out->name));
    ToriRSMapEd_GetString(&reader, out->base, sizeof(out->base));
    ToriRSMapEd_GetString(&reader, out->summary, sizeof(out->summary));
    ToriRSMapEd_GetString(&reader, out->tail, sizeof(out->tail));
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdRc_PutStates(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcStates* states)
{
    assert(out);
    assert(states);
    assert(states->count <= TORIRSMAPED_RC_STATES_MAX);
    ToriRSMapEd_PutString(out, states->tree_revision);
    ToriRSMapEd_PutString(out, states->open);
    ToriRSMapEd_PutU32(out, states->count);
    for( uint32_t i = 0; i < states->count; i++ )
    {
        const struct ToriRSMapEdRcState* row = &states->rows[i];
        ToriRSMapEd_PutString(out, row->name);
        ToriRSMapEd_PutU32(out, row->kind);
        ToriRSMapEd_PutString(out, row->revision);
        ToriRSMapEd_PutU32(out, row->state);
        ToriRSMapEd_PutU32(out, (uint32_t)row->pid);
        ToriRSMapEd_PutU32(out, (uint32_t)((uint64_t)row->built_unix & 0xffffffffu));
        ToriRSMapEd_PutU32(out, (uint32_t)((uint64_t)row->built_unix >> 32));
        ToriRSMapEd_PutU32(out, row->client_revconfig);
    }
}

int
ToriRSMapEdRc_GetStates(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcStates* out)
{
    struct ToriRSMapEdReader reader;
    uint32_t count;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    ToriRSMapEd_GetString(&reader, out->tree_revision, sizeof(out->tree_revision));
    ToriRSMapEd_GetString(&reader, out->open, sizeof(out->open));
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_RC_STATES_MAX )
        return 0;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct ToriRSMapEdRcState* row = &out->rows[i];
        uint32_t low;
        uint32_t high;
        ToriRSMapEd_GetString(&reader, row->name, sizeof(row->name));
        row->kind = ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, row->revision, sizeof(row->revision));
        row->state = ToriRSMapEd_GetU32(&reader);
        row->pid = (int32_t)ToriRSMapEd_GetU32(&reader);
        low = ToriRSMapEd_GetU32(&reader);
        high = ToriRSMapEd_GetU32(&reader);
        row->built_unix = (int64_t)(((uint64_t)high << 32) | low);
        row->client_revconfig = ToriRSMapEd_GetU32(&reader);
    }
    out->count = count;
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdRc_PutChanges(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcChanges* changes)
{
    assert(out);
    assert(changes);
    assert(changes->count <= TORIRSMAPED_RC_CHANGES_MAX);
    ToriRSMapEd_PutU32(out, changes->state);
    ToriRSMapEd_PutString(out, changes->world);
    ToriRSMapEd_PutString(out, changes->note);
    ToriRSMapEd_PutU32(out, (uint32_t)((uint64_t)changes->read_unix & 0xffffffffu));
    ToriRSMapEd_PutU32(out, (uint32_t)((uint64_t)changes->read_unix >> 32));
    ToriRSMapEd_PutU32(out, changes->more);
    ToriRSMapEd_PutU32(out, changes->count);
    for( uint32_t i = 0; i < changes->count; i++ )
    {
        const struct ToriRSMapEdRcChange* row = &changes->rows[i];
        ToriRSMapEd_PutU32(out, row->repo);
        ToriRSMapEd_PutU32(out, row->group);
        ToriRSMapEd_PutString(out, row->code);
        ToriRSMapEd_PutU32(out, row->unsubmitted);
        ToriRSMapEd_PutString(out, row->path);
    }
}

int
ToriRSMapEdRc_GetChanges(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcChanges* out)
{
    struct ToriRSMapEdReader reader;
    uint32_t count;
    uint32_t low;
    uint32_t high;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->state = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->world, sizeof(out->world));
    ToriRSMapEd_GetString(&reader, out->note, sizeof(out->note));
    low = ToriRSMapEd_GetU32(&reader);
    high = ToriRSMapEd_GetU32(&reader);
    out->read_unix = (int64_t)(((uint64_t)high << 32) | low);
    out->more = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_RC_CHANGES_MAX )
        return 0;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct ToriRSMapEdRcChange* row = &out->rows[i];
        row->repo = ToriRSMapEd_GetU32(&reader);
        row->group = ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, row->code, sizeof(row->code));
        row->unsubmitted = ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, row->path, sizeof(row->path));
    }
    out->count = count;
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdRc_PutDiscard(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcDiscard* discard)
{
    assert(out);
    assert(discard);
    ToriRSMapEd_PutU32(out, discard->ok);
    ToriRSMapEd_PutU32(out, discard->repo);
    ToriRSMapEd_PutString(out, discard->path);
    ToriRSMapEd_PutString(out, discard->reason);
}

int
ToriRSMapEdRc_GetDiscard(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcDiscard* out)
{
    struct ToriRSMapEdReader reader;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->ok = ToriRSMapEd_GetU32(&reader);
    out->repo = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->path, sizeof(out->path));
    ToriRSMapEd_GetString(&reader, out->reason, sizeof(out->reason));
    return ToriRSMapEd_ReaderDone(&reader);
}

/* ---- git status ------------------------------------------------------------ */

void
ToriRSMapEdRc_ParseStatus(
    const char* text,
    size_t length,
    uint32_t repo,
    const char* world,
    const char* prefix,
    struct ToriRSMapEdRcChanges* out)
{
    size_t at = 0;
    size_t const prefix_length = prefix ? strlen(prefix) : 0;

    assert(world);
    assert(out);
    if( length == 0 )
        return;
    assert(text);
    /* -z records: "XY <path>\0"; a rename or copy ("R", "C") is followed by
     * its source path as a record of its own, which is skipped (the server
     * asks with --no-renames, so none come; a newer git's default is kept
     * readable all the same). */
    while( at < length )
    {
        const char* record = text + at;
        size_t const n = strnlen(record, length - at);
        int const renamed = n >= 1 && (record[0] == 'R' || record[0] == 'C');
        at += n + 1;
        if( n >= 4 && record[2] == ' ' && strncmp(record + 3, prefix ? prefix : "", prefix_length) == 0 )
        {
            const char* path = record + 3 + prefix_length;
            int const keep = repo == TORIRSMAPED_RC_REPO_MAIN || ToriRSMapEdRc_PathIsWorlds(path, world);
            if( keep && strlen(path) < TORIRSMAPED_RC_PATH_MAX )
            {
                if( out->count < TORIRSMAPED_RC_CHANGES_MAX )
                {
                    struct ToriRSMapEdRcChange* row = &out->rows[out->count++];
                    memset(row, 0, sizeof(*row));
                    row->repo = repo;
                    row->code[0] = record[0];
                    row->code[1] = record[1];
                    row->code[2] = '\0';
                    snprintf(row->path, sizeof(row->path), "%s", path);
                    row->group = ToriRSMapEdRc_GroupOf(repo, row->path);
                }
                else
                    out->more++;
            }
        }
        if( renamed && at < length )
            at += strnlen(text + at, length - at) + 1;
    }
}
