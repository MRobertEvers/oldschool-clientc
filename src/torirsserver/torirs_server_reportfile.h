#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_REPORTFILE_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_REPORTFILE_H

/*
 * The files of the reports players send: "Report game bug" and "Report abuse"
 * on the chatbox's Report button.
 *
 *   <saves>/reports/<account>/<yyyymmdd-hhmmss>-bug.ini
 *   <saves>/reports/<account>/<yyyymmdd-hhmmss>-abuse.ini
 *
 * One file a report, filed under the account that sent it, as the session
 * recordings are (torirs_server_recording.h), and written as a save is
 * (ToriRSServer_SaveWriteText: atomic, with a save's permissions). The time in
 * the name is UTC. The text in a file is UTF-8 on one line; what the client
 * sends is cp1252 (ToriRSServer_ReportCleanText).
 *
 * Nothing here knows what a player is, so the website reads the same files for
 * its staff page (websiteserver/website_site.c, /admin/reports). Who may
 * report, how often, and what a reported player said are the world's:
 * torirs_server_report.h.
 *
 * These are people's words about people. They stay in the saves directory: not
 * in a log line, not in the telemetry, on no page but the staff's; and they go
 * after TORIRSSERVER_REPORT_KEEP_DAYS.
 */

#include "net/chat_huffman.h"

#include <stddef.h>

/** How long a report is kept, in days: the one place this is said. The world
 *  deletes older files once a day (ToriRSServer_ReportFilesSweep), and the
 *  staff page shows none of them. */
#define TORIRSSERVER_REPORT_KEEP_DAYS 90

/** The most characters of a bug report's description, and of its
 *  instructions: the client sends neither above this (bug_report, 3116). */
#define TORIRSSERVER_REPORT_TEXT_MAX 500
/** The most characters of a player's name. */
#define TORIRSSERVER_REPORT_NAME_MAX 12
/** The most lines of the reported player's public chat a report carries. */
#define TORIRSSERVER_REPORT_SAID_MAX 10
/** A character of cp1252 is at most three bytes of UTF-8. */
#define TORIRSSERVER_REPORT_UTF8(chars) ((chars) * 3 + 1)
/** An account's name in a path (ToriRSServer_SaveFileName), and a file's. */
#define TORIRSSERVER_REPORT_KEY_MAX 32
#define TORIRSSERVER_REPORT_FILE_MAX 32

enum ToriRSServerReportKind
{
    TORIRSSERVER_REPORT_BUG = 0,
    TORIRSSERVER_REPORT_ABUSE = 1,
    TORIRSSERVER_REPORT_KINDS,
};

/** A line the reported player said aloud, and when (unix seconds). */
struct ToriRSServerReportSaid
{
    long long time;
    char text[TORIRSSERVER_REPORT_UTF8(CHAT_HUFFMAN_TEXT_MAX)];
};

struct ToriRSServerReport
{
    enum ToriRSServerReportKind kind;
    /** Unix seconds. */
    long long time;
    /** Who sent it: the account's save name, the name they show, whether they
     *  are staff, where they stood, and the revision they played. */
    char account[TORIRSSERVER_REPORT_KEY_MAX];
    char name[TORIRSSERVER_REPORT_UTF8(TORIRSSERVER_REPORT_NAME_MAX)];
    int staff;
    int x, z, level;
    int revision;

    /** BUG. */
    char description[TORIRSSERVER_REPORT_UTF8(TORIRSSERVER_REPORT_TEXT_MAX)];
    char instructions[TORIRSSERVER_REPORT_UTF8(TORIRSSERVER_REPORT_TEXT_MAX)];

    /** ABUSE: the name the form was filled in with, and the account that shows
     *  it when it was in the game or had spoken lately, else "". */
    char reported[TORIRSSERVER_REPORT_UTF8(TORIRSSERVER_REPORT_NAME_MAX)];
    char reported_account[TORIRSSERVER_REPORT_KEY_MAX];
    /** The rule as the client's list numbers it: one more than the wire's. */
    int rule;
    /** Staff ticked "Mute player". Never set for anybody else. */
    int mute;
    /** What the reported player said aloud before the report, oldest first. */
    int said_count;
    struct ToriRSServerReportSaid said[TORIRSSERVER_REPORT_SAID_MAX];
};

/** One report's file, without what is in it. */
struct ToriRSServerReportFile
{
    long long time;
    enum ToriRSServerReportKind kind;
    char account[TORIRSSERVER_REPORT_KEY_MAX];
    char file[TORIRSSERVER_REPORT_FILE_MAX];
};

/**
 * `text` (cp1252, as a client sends it) as one line of UTF-8: at most
 * `max_chars` characters, every control character a space, no space at either
 * end. "" when nothing is left. `out` holds TORIRSSERVER_REPORT_UTF8(max_chars).
 */
void
ToriRSServer_ReportCleanText(
    const char* text,
    int max_chars,
    char* out,
    size_t cap);

/** Write `report` to its file. 1 when it is on disk; a failure is said on
 *  stderr, without the report's text. */
int
ToriRSServer_ReportFileWrite(const struct ToriRSServerReport* report);

/** Read one back. 0 for a name that is not a report's, or no such file. */
int
ToriRSServer_ReportFileRead(
    const char* account,
    const char* file,
    struct ToriRSServerReport* report);

/** Every report's file, newest first, or only `account`'s when it is not "".
 *  Returns how many; the caller frees *out (ToriMem_Net()). */
int
ToriRSServer_ReportFiles(
    const char* account,
    struct ToriRSServerReportFile** out);

/** Delete every report older than TORIRSSERVER_REPORT_KEEP_DAYS at `now` (unix
 *  seconds), and an account's directory that is left empty. Returns how many
 *  reports went. */
int
ToriRSServer_ReportFilesSweep(long long now);

#endif
