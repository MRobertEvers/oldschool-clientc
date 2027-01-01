/*
 * The chatbox's two reports in the world (torirs_server_report.h): a kept one of
 * each kind read back from its file, the evidence of an abuse report, one too
 * soon, one too many, one that says nothing, one by a modified client, and the
 * age at which a file goes.
 *
 * Included into torirs_server_world_selftest.c after friendchat_selftest.u.h,
 * whose helpers it uses. It writes to a directory of its own under the
 * temporary one. A file's name has the second in it, so a report that follows
 * another within the second is sent under another account: the pause between two
 * of a kind keeps real ones apart. Run alone with
 * TORIRSSERVER_SELFTEST_REPORT_ONLY=1.
 */

/* Was a game message with `text` in it sent? */
static int
report_selftest_told(
    const struct ToriRSServerCapture* cap,
    const char* text)
{
    size_t const want = strlen(text);

    for( int nth = 0;; nth++ )
    {
        int const i = ToriRSServer_CaptureFindNamed(cap, PKT_NAME_MESSAGE_GAME, nth);

        if( i < 0 )
            return 0;
        for( int at = 0; at + (int)want <= cap->packets[i].len; at++ )
        {
            if( memcmp(cap->packets[i].data + at, text, want) == 0 )
                return 1;
        }
    }
}

static void
report_selftest_bug(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerCapture* cap,
    const char* description,
    const char* instructions)
{
    uint8_t body[2048];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, body, sizeof(body));
    wire_in_bug_report(&w, 0, description, instructions);
    ToriRSServer_CaptureBegin(player->world, cap);
    selftest_handle(player, PKTOUT_NAME_BUG_REPORT, body, (int)w.wpos);
    ToriRSServer_CaptureEnd(player->world);
}

static void
report_selftest_abuse(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerCapture* cap,
    const char* name,
    int rule,
    int mute)
{
    uint8_t body[64];
    struct RsprotBuf w;

    rsprot_buf_wrap(&w, body, sizeof(body));
    wire_in_send_snapshot(&w, name, rule, mute);
    ToriRSServer_CaptureBegin(player->world, cap);
    selftest_handle(player, PKTOUT_NAME_SEND_SNAPSHOT, body, (int)w.wpos);
    ToriRSServer_CaptureEnd(player->world);
}

static void
report_selftest_say(
    struct ToriRSServerPlayer* player,
    int type,
    const char* text)
{
    uint8_t body[3 + CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
    int packed;

    body[0] = (uint8_t)type;
    body[1] = 0;
    body[2] = 0;
    packed = chat_huffman_pack(body + 3, (int)sizeof(body) - 3, text);
    selftest_handle(player, PKTOUT_NAME_MESSAGE_PUBLIC, body, 3 + packed);
}

/* The newest report of `account`, and how many there are. */
static int
report_selftest_newest(
    const char* account,
    struct ToriRSServerReport* out)
{
    struct ToriRSServerReportFile* files;
    int const count = ToriRSServer_ReportFiles(account, &files);

    memset(out, 0, sizeof(*out));
    if( count > 0 )
        SELFTEST_CHECK(
            ToriRSServer_ReportFileRead(files[0].account, files[0].file, out),
            "the newest report is read back");
    ToriMem_Free(ToriMem_Net(), files);
    return count;
}

/* Does the capture open the report form, its init (script 5084) told to keep the
 * name that the client has (`fill` 0), or to fill in `name`? */
static int
report_selftest_form(
    struct ToriRSServerCapture* cap,
    int fill,
    const char* name)
{
    uint8_t body[64];
    struct RsprotBuf w;

    /* The types, then the arguments from the last to the first, then the id. */
    rsprot_buf_wrap(&w, body, sizeof(body));
    rsprot_pjstr(&w, "iis");
    rsprot_pjstr(&w, name);
    rsprot_p4_1234(&w, fill);
    rsprot_p4_1234(&w, 1);
    rsprot_p4_1234(&w, 5084);
    if( ToriRSServer_CaptureFindNamed(cap, PKT_NAME_IF_OPENSUB, 0) < 0 )
        return 0;
    for( int i = 0; i < cap->count; i++ )
    {
        if( cap->packets[i].name == PKT_NAME_RUNCLIENTSCRIPT &&
            cap->packets[i].len == (int)w.wpos && memcmp(cap->packets[i].data, body, w.wpos) == 0 )
            return 1;
    }
    return 0;
}

static void
report_selftest_press(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerCapture* cap,
    const char* component,
    int op)
{
    int const uid = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_COMPONENT, component);
    uint8_t button[6] = {
        (uint8_t)(uid >> 24), (uint8_t)(uid >> 16), (uint8_t)(uid >> 8), (uint8_t)uid, 0xff, 0xff,
    };

    SELFTEST_CHECK(uid > 0, "%s is a component", component);
    ToriRSServer_CaptureBegin(player->world, cap);
    selftest_handle(player, PKTOUT_NAME_IF_BUTTON1 + op - 1, button, sizeof(button));
    ToriRSServer_CaptureEnd(player->world);
}

/* Each way to the form of "Report abuse": the button, the name on any line of the
 * chatbox and of the split private chat, and a player in the world. */
static void
report_selftest_ways_in(
    struct ToriRSServerPlayer* reporter,
    struct ToriRSServerPlayer* talker,
    struct ToriRSServerCapture* cap)
{
    static const char* const lines[] = { "chatbox:line0", "chatbox:line37", "chatbox:line499" };
    static const char* const split[] = { "pm_chat:pm1", "pm_chat:pm5" };
    struct ToriRSServer* const srv = reporter->world;
    int const pid = ToriRSServer_WirePlayerIndex(talker->pid);
    uint8_t body[2] = { (uint8_t)(pid >> 8), (uint8_t)pid };

    if( !ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir()) &&
        !ToriRSServer_ScriptsLoad(srv, selftest_scripts_dir_from_src()) )
    {
        fprintf(stderr, "  skip: the ways in, no compiled script pack\n");
        return;
    }

    report_selftest_press(reporter, cap, "chatbox:reportabuse", 2);
    SELFTEST_CHECK(report_selftest_form(cap, 1, ""), "the button: an empty form");
    for( size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++ )
    {
        report_selftest_press(reporter, cap, lines[i], 8);
        SELFTEST_CHECK(report_selftest_form(cap, 0, ""), "Report on %s keeps the name", lines[i]);
    }
    for( size_t i = 0; i < sizeof(split) / sizeof(split[0]); i++ )
    {
        report_selftest_press(reporter, cap, split[i], 9);
        SELFTEST_CHECK(report_selftest_form(cap, 0, ""), "Report on %s keeps the name", split[i]);
    }
    report_selftest_press(reporter, cap, "chatbox:line37", 7);
    SELFTEST_CHECK(!report_selftest_form(cap, 0, ""), "another row of a line opens no form");

    ToriRSServer_CaptureBegin(srv, cap);
    selftest_handle(reporter, PKTOUT_NAME_OPPLAYER8, body, sizeof(body));
    ToriRSServer_CaptureEnd(srv);
    SELFTEST_CHECK(
        report_selftest_form(cap, 1, talker->display_name), "Report on a player: their name");

    /* Just sent one: no form that would be lost. */
    reporter->reports.counted = 1;
    reporter->reports.day = (long long)time(NULL) / 86400;
    reporter->reports.last[TORIRSSERVER_REPORT_ABUSE] = (long long)time(NULL);
    report_selftest_press(reporter, cap, "chatbox:line0", 8);
    SELFTEST_CHECK(
        !report_selftest_form(cap, 0, "") &&
            report_selftest_told(cap, "before you send another abuse report."),
        "too soon after the last: said instead");
    ToriRSServer_ScriptsFree(srv);
    memset(&reporter->reports, 0, sizeof(reporter->reports));
}

static void
selftest_report(struct ToriRSServer* srv)
{
    static struct ToriRSServerCapture cap;
    static struct ToriRSServerReport r;
    struct ToriRSServerPlayer* reporter;
    struct ToriRSServerPlayer* talker;
    char dir[1024];
    char saves_was[1024];
    char long_text[700];
    const char* saves = getenv("TORIRSSERVER_SAVES");
    const char* tmp = getenv("TMPDIR");
    long long const now = (long long)time(NULL);
    int account_admin_was;
    int staff_level_was;

    fprintf(stderr, "ToriRSServer selftest: bug and abuse reports\n");
    snprintf(saves_was, sizeof(saves_was), "%s", saves ? saves : "");
    snprintf(
        dir,
        sizeof(dir),
        "%s/torirs_report_selftest_%lld_%p",
        tmp && tmp[0] ? tmp : ".",
        now,
        (void*)&cap);
#ifdef _WIN32
    _putenv_s("TORIRSSERVER_SAVES", dir);
#else
    setenv("TORIRSSERVER_SAVES", dir, 1);
#endif

    reporter = srv->active_player;
    assert(reporter);
    talker = ToriRSServer_WorldAddPlayer(srv, NULL);
    SELFTEST_CHECK(talker != NULL, "a second player to report");
    if( !talker )
        return;
    ToriRSServer_WorldPlayerInit(talker);
    ToriRSServer_WorldSetDisplayName(reporter, "Rep Orter");
    ToriRSServer_WorldSetDisplayName(talker, "Loud One");
    snprintf(talker->account_name, sizeof(talker->account_name), "loudaccount");
    account_admin_was = reporter->account_admin;
    staff_level_was = reporter->staff_level;
    reporter->account_admin = 0;
    reporter->staff_level = 0;
    memset(&reporter->reports, 0, sizeof(reporter->reports));
    report_selftest_ways_in(reporter, talker, &cap);

    /* A bug report, kept. The line feed and what follows it stay one line. */
    SELFTEST_CHECK(
        ToriRSServer_ReportReady(reporter, TORIRSSERVER_REPORT_BUG),
        "nothing sent yet: a report would be kept");
    report_selftest_bug(
        reporter,
        &cap,
        " The door\nrule=9 is \x80"
        "5,<br>shut\x07. ",
        "Open it");
    SELFTEST_CHECK(report_selftest_newest("rep_orter", &r) == 1, "one report is on disk");
    SELFTEST_CHECK(
        r.kind == TORIRSSERVER_REPORT_BUG && r.rule == 0 &&
            strcmp(
                r.description,
                "The door rule=9 is \xe2\x82\xac"
                "5,<br>shut .") == 0,
        "its description, one clean line of UTF-8: \"%s\"",
        r.description);
    SELFTEST_CHECK(
        strcmp(r.instructions, "Open it") == 0 && strcmp(r.name, "Rep Orter") == 0 &&
            strcmp(r.account, "rep_orter") == 0 && !r.staff,
        "its instructions, and who sent it");
    SELFTEST_CHECK(
        r.x == reporter->x && r.z == reporter->z && r.level == reporter->level && r.time >= now &&
            r.time <= now + 60,
        "where and when");
    SELFTEST_CHECK(
        !report_selftest_told(&cap, "not kept"),
        "and nothing is said against the client's own \"submitted\"");
    SELFTEST_CHECK(
        ToriRSServer_ReportSent(reporter, TORIRSSERVER_REPORT_BUG) &&
            !ToriRSServer_ReportSent(reporter, TORIRSSERVER_REPORT_BUG),
        "content is told once that it came");

    /* A second at once: not kept, and said so; a relogin does not help. */
    report_selftest_bug(reporter, &cap, "The door is shut again.", "");
    SELFTEST_CHECK(report_selftest_newest("rep_orter", &r) == 1, "a second at once is not kept");
    SELFTEST_CHECK(
        report_selftest_told(&cap, "Your bug report was not kept. Please wait "),
        "and the player is told");
    memset(&reporter->reports, 0, sizeof(reporter->reports));
    ToriRSServer_CaptureBegin(srv, &cap);
    SELFTEST_CHECK(
        !ToriRSServer_ReportReady(reporter, TORIRSSERVER_REPORT_BUG),
        "nor after logging in again: the files are counted");
    ToriRSServer_CaptureEnd(srv);
    SELFTEST_CHECK(
        report_selftest_told(&cap, "before you send another bug report."),
        "with the words for a window that does not open");
    SELFTEST_CHECK(
        ToriRSServer_ReportReady(reporter, TORIRSSERVER_REPORT_ABUSE),
        "an abuse report is another kind");

    /* The day's ten. */
    reporter->reports.last[TORIRSSERVER_REPORT_BUG] = 0;
    reporter->reports.today[TORIRSSERVER_REPORT_BUG] = 10;
    report_selftest_bug(reporter, &cap, "The door is shut for the eleventh time.", "");
    SELFTEST_CHECK(
        report_selftest_newest("rep_orter", &r) == 1 &&
            report_selftest_told(&cap, "You have sent 10 bug reports today"),
        "the eleventh of a day is not kept, and said so");
    reporter->reports.day--;
    SELFTEST_CHECK(
        ToriRSServer_ReportReady(reporter, TORIRSSERVER_REPORT_BUG),
        "the next day begins at nothing");

    /* Text the client would not send. */
    memset(long_text, 'a', sizeof(long_text));
    long_text[sizeof(long_text) - 1] = '\0';
    report_selftest_bug(reporter, &cap, " \n\t ", long_text);
    SELFTEST_CHECK(
        report_selftest_newest("rep_orter", &r) == 1 &&
            report_selftest_told(&cap, "It does not say anything."),
        "a description of nothing but spaces is not kept");
    memset(&reporter->reports, 0, sizeof(reporter->reports));
    snprintf(reporter->account_name, sizeof(reporter->account_name), "longwriter");
    report_selftest_bug(reporter, &cap, long_text, long_text);
    SELFTEST_CHECK(
        report_selftest_newest("longwriter", &r) == 1 &&
            strlen(r.description) == TORIRSSERVER_REPORT_TEXT_MAX &&
            strlen(r.instructions) == TORIRSSERVER_REPORT_TEXT_MAX,
        "699 characters are cut to the protocol's 500");

    /* An abuse report, with what was said aloud: the last ten lines, and
     * nothing of a friends-chat line. */
    for( int i = 0; i < 12; i++ )
    {
        char line[32];

        snprintf(line, sizeof(line), "line %d", i);
        report_selftest_say(talker, 0, line);
    }
    report_selftest_say(talker, 2, "/a word among friends");
    snprintf(reporter->account_name, sizeof(reporter->account_name), "crossone");
    report_selftest_abuse(reporter, &cap, "loud one", 15, 1);
    SELFTEST_CHECK(
        report_selftest_newest("crossone", &r) == 1 && r.kind == TORIRSSERVER_REPORT_ABUSE,
        "an abuse report is on disk");
    SELFTEST_CHECK(
        strcmp(r.reported, "loud one") == 0 && strcmp(r.reported_account, "loudaccount") == 0 &&
            r.rule == 16,
        "whom, their account, and the client's rule 16: \"%s\" %s %d",
        r.reported,
        r.reported_account,
        r.rule);
    SELFTEST_CHECK(r.mute == 0, "a mute asked for by somebody who is not staff is not noted");
    SELFTEST_CHECK(
        r.said_count == TORIRSSERVER_REPORT_SAID_MAX && strcmp(r.said[0].text, "line 2") == 0 &&
            strcmp(r.said[r.said_count - 1].text, "line 11") == 0 && r.said[0].time >= now,
        "the last ten lines they said aloud, oldest first: %d",
        r.said_count);
    SELFTEST_CHECK(
        report_selftest_told(&cap, "Thank-you, your abuse report has been received"),
        "and the player is thanked");
    report_selftest_abuse(reporter, &cap, "Loud One", 15, 0);
    SELFTEST_CHECK(
        report_selftest_newest("crossone", &r) == 1 &&
            report_selftest_told(&cap, "Your abuse report was not kept. Please wait ") &&
            !report_selftest_told(&cap, "Thank-you"),
        "a second at once is not kept, and nobody is thanked");

    /* Two names with one name37 ("_Bob" and "Bob"), and a name that has passed
     * to another account: nobody answers for what somebody else said. */
    {
        struct ToriRSServerPlayer* other = ToriRSServer_WorldAddPlayer(srv, NULL);

        SELFTEST_CHECK(other != NULL, "a third player");
        if( other )
        {
            ToriRSServer_WorldPlayerInit(other);
            ToriRSServer_WorldSetDisplayName(other, "_Loud One");
            report_selftest_say(other, 0, "not loud one's words");
            snprintf(reporter->account_name, sizeof(reporter->account_name), "crosstwo");
            memset(&reporter->reports, 0, sizeof(reporter->reports));
            report_selftest_abuse(reporter, &cap, "Loud\xa0One", 15, 0);
            SELFTEST_CHECK(
                report_selftest_newest("crosstwo", &r) == 1 &&
                    strcmp(r.reported_account, "loudaccount") == 0 && r.said_count > 0 &&
                    strcmp(r.said[r.said_count - 1].text, "line 11") == 0,
                "Loud One is not charged with _Loud One's line");
            /* The name a private line stands under is the one "Report" on it
             * fills in. */
            {
                uint8_t body[8 + CHAT_HUFFMAN_PACK_CAP(CHAT_HUFFMAN_TEXT_MAX)];
                uint64_t const to = (uint64_t)strtobase37(reporter->display_name);
                int const packed = chat_huffman_pack(body + 8, (int)sizeof(body) - 8, "psst");
                int at;
                int found = 0;

                for( int i = 0; i < 8; i++ )
                    body[i] = (uint8_t)(to >> (56 - 8 * i));
                ToriRSServer_CaptureBegin(srv, &cap);
                selftest_handle(other, PKTOUT_NAME_MESSAGE_PRIVATE, body, 8 + packed);
                ToriRSServer_CaptureEnd(srv);
                at = ToriRSServer_CaptureFindNamed(&cap, PKT_NAME_MESSAGE_PRIVATE, 0);
                for( int i = 0; at >= 0 && i + 9 <= cap.packets[at].len; i++ )
                    found |= memcmp(cap.packets[at].data + i, "_Loud One", 9) == 0;
                SELFTEST_CHECK(found, "a private line from _Loud One is not Loud One's");
            }
            snprintf(other->display_name, sizeof(other->display_name), "Third");
            other->name37 = (int64_t)strtobase37("Third");
            report_selftest_say(other, 0, "said as Third");
            snprintf(other->display_name, sizeof(other->display_name), "Fourth");
            other->name37 = (int64_t)strtobase37("Fourth");
            snprintf(talker->display_name, sizeof(talker->display_name), "Third");
            talker->name37 = (int64_t)strtobase37("Third");
            snprintf(reporter->account_name, sizeof(reporter->account_name), "crossthree");
            memset(&reporter->reports, 0, sizeof(reporter->reports));
            report_selftest_abuse(reporter, &cap, "Third", 15, 0);
            SELFTEST_CHECK(
                report_selftest_newest("crossthree", &r) == 1 &&
                    strcmp(r.reported_account, "loudaccount") == 0 && r.said_count > 0 &&
                    strcmp(r.said[r.said_count - 1].text, "line 11") == 0,
                "whoever has the name now is not charged with what the last to have it said");
            snprintf(talker->display_name, sizeof(talker->display_name), "Loud One");
            talker->name37 = (int64_t)strtobase37("Loud One");
            ToriRSServer_WorldPlayerFree(srv, other->pid);
        }
    }

    /* Staff ask for a mute: noted, and told that there is none. The reported
     * player has left the game; what they said is still known. */
    ToriRSServer_WorldPlayerFree(srv, talker->pid);
    ToriRSServer_WorldTick(srv);
    ToriRSServer_WorldSetActive(srv, reporter);
    reporter->account_admin = 1;
    reporter->reports.last[TORIRSSERVER_REPORT_ABUSE] = 0;
    snprintf(reporter->account_name, sizeof(reporter->account_name), "staffmember");
    report_selftest_abuse(reporter, &cap, "Loud One", 6, 1);
    SELFTEST_CHECK(
        report_selftest_newest("staffmember", &r) == 1 && r.staff && r.mute == 1 &&
            strcmp(r.reported_account, "loudaccount") == 0 &&
            r.said_count == TORIRSSERVER_REPORT_SAID_MAX,
        "staff's request is noted, and the lines of a player who left are kept");
    SELFTEST_CHECK(report_selftest_told(&cap, "Nobody was muted"), "staff are told nobody was");

    /* A name nobody can have. */
    reporter->reports.last[TORIRSSERVER_REPORT_ABUSE] = 0;
    report_selftest_abuse(reporter, &cap, "../../etc/passwd", 6, 0);
    SELFTEST_CHECK(
        report_selftest_newest("staffmember", &r) == 1 &&
            report_selftest_told(&cap, "That is not a player's name."),
        "a name over twelve characters is not kept");
    snprintf(reporter->account_name, sizeof(reporter->account_name), "gossip");
    report_selftest_abuse(reporter, &cap, "Never Seen", 98, 0);
    SELFTEST_CHECK(
        report_selftest_newest("gossip", &r) == 1 && !r.reported_account[0] && r.said_count == 0 &&
            r.rule == 99,
        "somebody the world does not know is kept by name alone");

    /* A name no file can have (a development world's: no password, no save). */
    {
        char display[sizeof(reporter->display_name)];

        snprintf(display, sizeof(display), "%s", reporter->display_name);
        snprintf(reporter->display_name, sizeof(reporter->display_name), "?!");
        reporter->account_name[0] = '\0';
        memset(&reporter->reports, 0, sizeof(reporter->reports));
        report_selftest_bug(reporter, &cap, "The door is shut, and I am nobody.", "");
        SELFTEST_CHECK(
            report_selftest_told(&cap, "Nothing can be kept under your name."),
            "a name of nothing but signs: not kept, and said so");
        snprintf(reporter->display_name, sizeof(reporter->display_name), "%s", display);
    }

    /* The term. */
    memset(&r, 0, sizeof(r));
    r.kind = TORIRSSERVER_REPORT_BUG;
    snprintf(r.account, sizeof(r.account), "longago");
    snprintf(r.description, sizeof(r.description), "old");
    r.time = now - (TORIRSSERVER_REPORT_KEEP_DAYS + 1) * 86400LL;
    SELFTEST_CHECK(ToriRSServer_ReportFileWrite(&r), "a report from 91 days ago");
    r.time = now - (TORIRSSERVER_REPORT_KEEP_DAYS - 1) * 86400LL;
    snprintf(r.account, sizeof(r.account), "lately");
    SELFTEST_CHECK(ToriRSServer_ReportFileWrite(&r), "and one from 89");
    srv->reports_swept_day = 0;
    ToriRSServer_WorldTick(srv);
    SELFTEST_CHECK(
        report_selftest_newest("longago", &r) == 0 && report_selftest_newest("lately", &r) == 1,
        "the first tick of a day deletes the one that is over the term, and only it");

    /* The clock set back: a second that comes twice loses nothing. */
    snprintf(r.account, sizeof(r.account), "twice");
    SELFTEST_CHECK(
        ToriRSServer_ReportFileWrite(&r) && ToriRSServer_ReportFileWrite(&r) &&
            report_selftest_newest("twice", &r) == 2,
        "two reports of one second are two files");

    /* The disk refuses: a file stands where the directory should. */
    {
        char blocked[1100];
        FILE* f;

        snprintf(blocked, sizeof(blocked), "%s/reports/nodisk", dir);
        f = fopen(blocked, "wb");
        assert(f);
        fclose(f);
        memset(&reporter->reports, 0, sizeof(reporter->reports));
        snprintf(reporter->account_name, sizeof(reporter->account_name), "nodisk");
        report_selftest_bug(reporter, &cap, "The door is shut, truly.", "");
        SELFTEST_CHECK(
            report_selftest_told(
                &cap,
                "Your bug report was not kept. The server could "
                "not write it"),
            "a report that cannot be written is said to be lost");
        report_selftest_bug(reporter, &cap, "The door is shut, truly.", "");
        SELFTEST_CHECK(
            report_selftest_told(&cap, "Please wait "), "and the disk is not asked again at once");
        remove(blocked);
    }

    /* Everything this wrote, away again. */
    ToriRSServer_ReportFilesSweep(now + (TORIRSSERVER_REPORT_KEEP_DAYS + 2) * 86400LL);
    {
        char path[1100];

        snprintf(path, sizeof(path), "%s/reports", dir);
        remove(path);
        remove(dir);
    }
#ifdef _WIN32
    _putenv_s("TORIRSSERVER_SAVES", saves_was);
#else
    if( saves )
        setenv("TORIRSSERVER_SAVES", saves_was, 1);
    else
        unsetenv("TORIRSSERVER_SAVES");
#endif
    reporter->account_name[0] = '\0';
    reporter->account_admin = account_admin_was;
    reporter->staff_level = staff_level_was;
    memset(&reporter->reports, 0, sizeof(reporter->reports));
}
