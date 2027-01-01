#include "torirs_server_report.h"

#include "mem/torirs_mem.h"
#include "net/jbase37.h"
#include "rsprot_buf.h"
#include "torirs_server.h"
#include "torirs_server_savefile.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* The speakers remembered at once; past this the one longest silent goes. A
 * kilobyte each, and the table grows only as people speak. */
#define REPORT_SPEAKERS_MAX 256
/* How old a line may be to go into a report. */
#define REPORT_SAID_SECONDS 600
#define REPORT_DAY_SECONDS 86400

/*
 * How often one account may report. No recording shows Jagex refusing one: what
 * is known of theirs is the ten bug reports a day the client stops at
 * (%varbit_bugreport_cap). A person needs longer than a minute to write one,
 * and seconds to pick the next of a few names that all advertise.
 */
static const struct
{
    int pause_seconds;
    int a_day;
    const char* what;
} k_report_limits[TORIRSSERVER_REPORT_KINDS] = {
    [TORIRSSERVER_REPORT_BUG] = { 60, 10, "bug report"   },
    [TORIRSSERVER_REPORT_ABUSE] = { 15, 30, "abuse report" },
};

/* --- what was said -------------------------------------------------------- */

struct ReportSaidLine
{
    long long time;
    char text[CHAT_HUFFMAN_TEXT_MAX + 1];
};

struct ReportSpeaker
{
    /** Whose lines these are. Not name37: "_Bob" and "Bob" are two players'
     *  names and one name37, and a name can pass to another account. */
    char account[TORIRSSERVER_REPORT_KEY_MAX];
    /** The name last shown, as ToriRSServer_SaveFileName has it. */
    char shown[TORIRSSERVER_REPORT_KEY_MAX];
    /** A ring; `next` is the oldest once `count` is full. */
    struct ReportSaidLine lines[TORIRSSERVER_REPORT_SAID_MAX];
    int count;
    int next;
};

struct ToriRSServerSaid
{
    struct ReportSpeaker* speakers;
    int count;
    int cap;
};

static long long
speaker_last_time(const struct ReportSpeaker* s)
{
    assert(s->count > 0);
    return s->lines[(s->next + TORIRSSERVER_REPORT_SAID_MAX - 1) % TORIRSSERVER_REPORT_SAID_MAX]
        .time;
}

static struct ReportSpeaker*
speaker_find(
    const struct ToriRSServerSaid* said,
    const char* account)
{
    for( int i = 0; i < said->count; i++ )
    {
        if( strcmp(said->speakers[i].account, account) == 0 )
            return &said->speakers[i];
    }
    return NULL;
}

/* The last to speak under the name `shown`: for somebody who has left. */
static struct ReportSpeaker*
speaker_find_shown(
    const struct ToriRSServerSaid* said,
    const char* shown)
{
    struct ReportSpeaker* found = NULL;

    for( int i = 0; i < said->count; i++ )
    {
        struct ReportSpeaker* const s = &said->speakers[i];

        if( strcmp(s->shown, shown) == 0 &&
            (!found || speaker_last_time(s) > speaker_last_time(found)) )
            found = s;
    }
    return found;
}

/* An entry for somebody who has none: a new one, or the longest silent's. */
static struct ReportSpeaker*
speaker_add(struct ToriRSServerSaid* said)
{
    struct ReportSpeaker* s;

    if( said->count < REPORT_SPEAKERS_MAX )
    {
        if( said->count == said->cap )
        {
            said->cap = said->cap ? said->cap * 2 : 4;
            said->speakers = ToriMem_Realloc(
                ToriMem_ServerWorld(), said->speakers, (size_t)said->cap * sizeof(*said->speakers));
            assert(said->speakers);
        }
        s = &said->speakers[said->count++];
    }
    else
    {
        s = &said->speakers[0];
        for( int i = 1; i < said->count; i++ )
        {
            if( speaker_last_time(&said->speakers[i]) < speaker_last_time(s) )
                s = &said->speakers[i];
        }
    }
    memset(s, 0, sizeof(*s));
    return s;
}

/* The name a player's files are under; a slot with no account (a bot, the
 * embedded world's) is filed by the name it shows. */
static void
report_account_key(
    const struct ToriRSServerPlayer* player,
    char* key,
    size_t cap)
{
    ToriRSServer_SaveFileName(player->account_name, key, cap);
    if( !key[0] )
        ToriRSServer_SaveFileName(player->display_name, key, cap);
}

void
ToriRSServer_ReportRememberSaid(
    struct ToriRSServerPlayer* player,
    const char* text)
{
    struct ToriRSServer* srv;
    struct ReportSpeaker* s;
    struct ReportSaidLine* line;
    char account[TORIRSSERVER_REPORT_KEY_MAX];

    assert(player);
    assert(text);
    srv = player->world;
    assert(srv);
    /* A slot nobody can name (a fixture's) cannot be reported by name. */
    report_account_key(player, account, sizeof(account));
    if( player->name37 == 0 || !account[0] )
        return;
    if( !srv->said )
    {
        srv->said = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*srv->said));
        assert(srv->said);
    }
    s = speaker_find(srv->said, account);
    if( !s )
    {
        s = speaker_add(srv->said);
        snprintf(s->account, sizeof(s->account), "%s", account);
    }
    ToriRSServer_SaveFileName(player->display_name, s->shown, sizeof(s->shown));
    line = &s->lines[s->next];
    line->time = (long long)time(NULL);
    snprintf(line->text, sizeof(line->text), "%s", text);
    s->next = (s->next + 1) % TORIRSSERVER_REPORT_SAID_MAX;
    if( s->count < TORIRSSERVER_REPORT_SAID_MAX )
        s->count++;
}

static void
report_copy_said(
    const struct ReportSpeaker* s,
    struct ToriRSServerReport* report)
{
    for( int i = 0; i < s->count; i++ )
    {
        int const at =
            (s->next + TORIRSSERVER_REPORT_SAID_MAX - s->count + i) % TORIRSSERVER_REPORT_SAID_MAX;
        const struct ReportSaidLine* line = &s->lines[at];
        struct ToriRSServerReportSaid* out;

        if( report->time - line->time > REPORT_SAID_SECONDS )
            continue;
        out = &report->said[report->said_count++];
        out->time = line->time;
        ToriRSServer_ReportCleanText(
            line->text, CHAT_HUFFMAN_TEXT_MAX, out->text, sizeof(out->text));
    }
}

/* --- how often ------------------------------------------------------------ */

/* The account's reports so far: from its files once a session, and from zero
 * again when the day turns. */
static struct ToriRSServerReportTally*
report_tally(
    struct ToriRSServerPlayer* player,
    const char* key,
    long long now)
{
    struct ToriRSServerReportTally* tally = &player->reports;
    long long const day = now / REPORT_DAY_SECONDS;

    if( !tally->counted )
    {
        struct ToriRSServerReportFile* files;
        int const count = ToriRSServer_ReportFiles(key, &files);

        for( int i = count - 1; i >= 0; i-- )
        {
            tally->last[files[i].kind] = files[i].time;
            if( files[i].time / REPORT_DAY_SECONDS == day )
                tally->today[files[i].kind]++;
        }
        ToriMem_Free(ToriMem_Net(), files);
        tally->day = day;
        tally->counted = 1;
    }
    if( tally->day != day )
    {
        memset(tally->today, 0, sizeof(tally->today));
        tally->day = day;
    }
    return tally;
}

/* Why a report of `kind` would not be kept at `now`, as a sentence into `why`;
 * 1 when it would be. */
static int
report_allowed(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind,
    long long now,
    char* why,
    size_t cap)
{
    const struct ToriRSServerReportTally* tally;
    char key[TORIRSSERVER_REPORT_KEY_MAX];
    long long since;

    /* A development world lets in a name of nothing but signs, and keeps no
     * save of it either. */
    report_account_key(player, key, sizeof(key));
    if( !key[0] )
    {
        snprintf(why, cap, "Nothing can be kept under your name.");
        return 0;
    }
    tally = report_tally(player, key, now);
    since = now - tally->last[kind];
    if( tally->today[kind] >= k_report_limits[kind].a_day )
    {
        snprintf(
            why,
            cap,
            "You have sent %d %ss today, which is the most we take in a day.",
            tally->today[kind],
            k_report_limits[kind].what);
        return 0;
    }
    /* A clock set back makes `since` negative: that is no reason to wait. */
    if( since >= 0 && since < k_report_limits[kind].pause_seconds )
    {
        int const wait = (int)(k_report_limits[kind].pause_seconds - since);

        snprintf(
            why,
            cap,
            "Please wait %d second%s before you send another %s.",
            wait,
            wait == 1 ? "" : "s",
            k_report_limits[kind].what);
        return 0;
    }
    return 1;
}

int
ToriRSServer_ReportReady(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind)
{
    char why[128];

    assert(player);
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_REPORT_KINDS);
    player->reports.sent[kind] = 0;
    if( report_allowed(player, kind, (long long)time(NULL), why, sizeof(why)) )
        return 1;
    ToriRSServer_SendMessage(player, why);
    return 0;
}

int
ToriRSServer_ReportSent(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind)
{
    int sent;

    assert(player);
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_REPORT_KINDS);
    sent = player->reports.sent[kind];
    player->reports.sent[kind] = 0;
    return sent;
}

/* --- a report ------------------------------------------------------------- */

static void
report_not_kept(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind,
    const char* why)
{
    char line[200];

    snprintf(line, sizeof(line), "Your %s was not kept. %s", k_report_limits[kind].what, why);
    ToriRSServer_SendMessage(player, line);
}

/* The report's own fields but what it says; NULL when it is not taken, which
 * the player has then been told. Freed by the caller (ToriMem_Net()). */
static struct ToriRSServerReport*
report_begin(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind)
{
    struct ToriRSServerReport* report;
    long long const now = (long long)time(NULL);
    char why[128];

    player->reports.sent[kind] = 1;
    if( !report_allowed(player, kind, now, why, sizeof(why)) )
    {
        report_not_kept(player, kind, why);
        return NULL;
    }
    report = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*report));
    assert(report);
    report->kind = kind;
    report->time = now;
    report_account_key(player, report->account, sizeof(report->account));
    ToriRSServer_ReportCleanText(
        player->display_name, TORIRSSERVER_REPORT_NAME_MAX, report->name, sizeof(report->name));
    report->staff = player->staff_level > 0 || player->account_admin;
    report->x = player->x;
    report->z = player->z;
    report->level = player->level;
    report->revision = player->world->wire ? player->world->wire->revision : 0;
    return report;
}

/* Write it and count it. 1 when it is kept; otherwise the player is told. */
static int
report_keep(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerReport* report)
{
    struct ToriRSServerReportTally* tally = &player->reports;

    /* Also when it fails: a disk that refuses is not asked again by every
     * packet a client cares to send. */
    tally->last[report->kind] = report->time;
    if( !ToriRSServer_ReportFileWrite(report) )
    {
        report_not_kept(
            player, report->kind, "The server could not write it: please tell a member of staff.");
        return 0;
    }
    tally->today[report->kind]++;
    return 1;
}

void
ToriRSServer_ReportBug(
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    struct ToriRSServerReport* report;
    const char* description;
    const char* instructions;

    assert(player);
    assert(payload);
    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    /* The template number: the client's one form sends 0. */
    (void)rsprot_g1(&buf);
    description = rsprot_gjstr(&buf, NULL);
    instructions = rsprot_gjstr(&buf, NULL);
    /* wire_in_bug_report wrote it. */
    assert(rsprot_buf_ok(&buf));

    report = report_begin(player, TORIRSSERVER_REPORT_BUG);
    if( !report )
        return;
    ToriRSServer_ReportCleanText(
        description,
        TORIRSSERVER_REPORT_TEXT_MAX,
        report->description,
        sizeof(report->description));
    ToriRSServer_ReportCleanText(
        instructions,
        TORIRSSERVER_REPORT_TEXT_MAX,
        report->instructions,
        sizeof(report->instructions));
    if( report->description[0] )
        report_keep(player, report);
    else
        report_not_kept(player, TORIRSSERVER_REPORT_BUG, "It does not say anything.");
    ToriMem_Free(ToriMem_Net(), report);
}

/* The player who shows the name `shown` (ToriRSServer_SaveFileName's), if they
 * are in the game. */
static const struct ToriRSServerPlayer*
report_player_online(
    const struct ToriRSServer* srv,
    const char* shown)
{
    for( int i = 0; i < srv->player_count; i++ )
    {
        char key[TORIRSSERVER_REPORT_KEY_MAX];

        if( !srv->players[i].active )
            continue;
        ToriRSServer_SaveFileName(srv->players[i].display_name, key, sizeof(key));
        if( strcmp(key, shown) == 0 )
            return &srv->players[i];
    }
    return NULL;
}

void
ToriRSServer_ReportAbuse(
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len)
{
    struct RsprotBuf buf;
    struct ToriRSServerReport* report;
    const struct ToriRSServer* srv;
    const struct ToriRSServerPlayer* online;
    const struct ReportSpeaker* speaker = NULL;
    const char* name;
    char shown[TORIRSSERVER_REPORT_KEY_MAX];
    int rule;
    int mute;

    assert(player);
    assert(payload);
    srv = player->world;
    assert(srv);
    rsprot_buf_wrap_read(&buf, (void*)payload, (size_t)len);
    name = rsprot_gjstr(&buf, NULL);
    rule = rsprot_g1(&buf);
    mute = rsprot_g1(&buf);
    /* wire_in_send_snapshot wrote it. */
    assert(rsprot_buf_ok(&buf));

    report = report_begin(player, TORIRSSERVER_REPORT_ABUSE);
    if( !report )
        return;
    if( strlen(name) > TORIRSSERVER_REPORT_NAME_MAX || strtobase37(name) == 0 )
    {
        report_not_kept(player, TORIRSSERVER_REPORT_ABUSE, "That is not a player's name.");
        ToriMem_Free(ToriMem_Net(), report);
        return;
    }
    ToriRSServer_ReportCleanText(
        name, TORIRSSERVER_REPORT_NAME_MAX, report->reported, sizeof(report->reported));
    /* From the cleaned name: the client's no-break space is a space in it. */
    ToriRSServer_SaveFileName(report->reported, shown, sizeof(shown));
    report->rule = rule + 1;
    /* Only staff see the box, and only theirs counts. It is kept for whoever
     * reads the report: this server cannot mute anybody. */
    report->mute = report->staff && mute == 1;
    online = report_player_online(srv, shown);
    if( online )
    {
        report_account_key(online, report->reported_account, sizeof(report->reported_account));
        if( srv->said )
            speaker = speaker_find(srv->said, report->reported_account);
    }
    else if( srv->said )
    {
        speaker = speaker_find_shown(srv->said, shown);
        if( speaker )
            snprintf(
                report->reported_account, sizeof(report->reported_account), "%s", speaker->account);
    }
    if( speaker )
        report_copy_said(speaker, report);
    if( report_keep(player, report) )
    {
        /* The 2004 server's words, as LostCity has them (Engine-TS
         * ReportAbuseHandler.ts); no recording has an abuse report sent. */
        ToriRSServer_SendMessage(player, "Thank-you, your abuse report has been received");
        if( report->mute )
            ToriRSServer_SendMessage(player, "Nobody was muted: this server has no mute.");
    }
    ToriMem_Free(ToriMem_Net(), report);
}

/* --- the world ------------------------------------------------------------ */

void
ToriRSServer_ReportTick(struct ToriRSServer* srv)
{
    long long const now = (long long)time(NULL);
    int gone;

    assert(srv);
    if( now / REPORT_DAY_SECONDS == srv->reports_swept_day )
        return;
    srv->reports_swept_day = now / REPORT_DAY_SECONDS;
    gone = ToriRSServer_ReportFilesSweep(now);
    if( gone > 0 )
        fprintf(
            stderr,
            "torirsserver: %d report%s older than %d days deleted\n",
            gone,
            gone == 1 ? "" : "s",
            TORIRSSERVER_REPORT_KEEP_DAYS);
}

void
ToriRSServer_ReportShutdown(struct ToriRSServer* srv)
{
    assert(srv);
    if( !srv->said )
        return;
    ToriMem_Free(ToriMem_ServerWorld(), srv->said->speakers);
    ToriMem_Free(ToriMem_ServerWorld(), srv->said);
    srv->said = NULL;
}
