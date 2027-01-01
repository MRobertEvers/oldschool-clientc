#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_REPORT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_REPORT_H

/*
 * The reports players send from the chatbox's Report button: BUG_REPORT ("Report
 * game bug") and SEND_SNAPSHOT ("Report abuse"). The world checks each and keeps
 * it as one file (torirs_server_reportfile.h); staff read them on the website
 * (/admin/reports).
 *
 * ## What the player is told
 *
 * The client says "Your bug report has been submitted. Thank you." by itself,
 * whatever becomes of the packet, and also when it sends none (a description
 * under 15 characters: clientscript bugreport_submit). So the world speaks up
 * when a report was NOT kept, and content asks before it opens a window whether
 * one would be (`report_ready`), and after a press whether one came
 * (`report_sent`). A kept abuse report is confirmed: there the client says
 * nothing.
 *
 * ## How often
 *
 * k_report_limits (torirs_server_report.c): a pause between two of a kind, and a
 * number a day (UTC). The count is read once a session from the account's own
 * files, so logging in again does not begin it anew.
 *
 * ## The evidence
 *
 * An abuse report carries what the reported player last said aloud. Nothing
 * else in the server remembers a line once its tick is over, so this module
 * does, in memory only: the last TORIRSSERVER_REPORT_SAID_MAX public lines of
 * each of the last speakers, whether or not they are still in the game. They
 * reach the disk only in a report, and only those of the last ten minutes.
 * Friends-chat and private lines are not public and are not remembered.
 */

#include "torirs_server_reportfile.h"

#include <stdint.h>

struct ToriRSServer;
struct ToriRSServerPlayer;
struct ToriRSServerSaid;

/** What one player's account has sent; in ToriRSServerPlayer, zero at login. */
struct ToriRSServerReportTally
{
    /** The account's files were counted. */
    int counted;
    /** The UTC day `today` counts (days since 1970). */
    long long day;
    int today[TORIRSSERVER_REPORT_KINDS];
    /** When the last one was kept, unix seconds; 0 for never. */
    long long last[TORIRSSERVER_REPORT_KINDS];
    /** A report packet arrived since ToriRSServer_ReportSent last asked. */
    int sent[TORIRSSERVER_REPORT_KINDS];
};

/** BUG_REPORT: `p1 type, description\0, instructions\0` (wire_in_bug_report). */
void
ToriRSServer_ReportBug(
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len);

/** SEND_SNAPSHOT: `name\0, p1 rule, p1 mute` (wire_in_send_snapshot). */
void
ToriRSServer_ReportAbuse(
    struct ToriRSServerPlayer* player,
    const uint8_t* payload,
    int len);

/** Would a report of `kind` from `player` be kept now? 0 tells the player why
 *  not. Asked before a report window opens, so ToriRSServer_ReportSent then
 *  answers for that window alone. */
int
ToriRSServer_ReportReady(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind);

/** Did a report of `kind` arrive from `player` since this was last asked? */
int
ToriRSServer_ReportSent(
    struct ToriRSServerPlayer* player,
    enum ToriRSServerReportKind kind);

/** `player` said `text` aloud (cp1252). */
void
ToriRSServer_ReportRememberSaid(
    struct ToriRSServerPlayer* player,
    const char* text);

/** Once a tick: the first of each UTC day, and of a run, deletes the reports
 *  that are too old. */
void
ToriRSServer_ReportTick(struct ToriRSServer* srv);

/** The world's end: what was said is forgotten. */
void
ToriRSServer_ReportShutdown(struct ToriRSServer* srv);

#endif
