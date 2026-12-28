/*
 * The listening socket, and nothing else.
 *
 * Everything that used to make this file long has moved:
 *
 *   torirs_server_host.c       the poll loop over every connection, the tick,
 *                        and the login/logout work queue
 *   torirs_server_session.c    the login handshake and inbound framing, as a state
 *                        machine rather than a run of blocking reads
 *   torirs_server_transport.c  where the bytes come from
 *   torirs_server_boot.c       the loader order
 *
 * What is left is the part that is genuinely about *starting* a socket server:
 * parsing the port, binding, and booting the static data in the right order. An
 * in-process server (torirs_server_embed.c) shares everything else and has none
 * of this.
 *
 * The `serve()` that used to live here — one connection, its own world, a
 * forked child per JS5 download — is gone. See torirs_server_host.h for what
 * replaced it and why.
 *
 *   make -C src ToriRSServer
 *   src/build/torirsserver [port]
 *   src/torirs --manifest manifests/manifest_osrs243_localnet.ini --user test --pass test
 *
 * Env:
 *   TORIRSSERVER_VERBOSE=1   log every packet in and out
 *   TORIRSSERVER_CACHE=dir   cache to read obj metadata from (default cache.osrs243.baked)
 *   TORIRSSERVER_CACHE_REVISION=N  that cache's revision (default 243; 1 for cache.osrs1):
 *                            every decoder opens it with the (oldschool, dat2, N) profile
 *   TORIRSSERVER_CONTENT=dir content tree (default OSRS-Content/osrs-content)
 *   TORIRSSERVER_SCRIPTS=dir compiled script pack (default the boot world's `[sources] scripts`,
 *                            build/scripts/<world> of the content tree)
 *   TORIRSSERVER_HOME=x,z    tile to log in on (default 3222,3218 — Lumbridge castle
 *                       courtyard, beside Hans; the scene's origin zone is
 *                       derived from it)
 *   TORIRSSERVER_STAFF_LEVEL=0..3 advertise rev239 staff privilege; isolated UI
 *                       harnesses use 2 so typed ::commands take the golden
 *                       CLIENT_CHEAT path (default 0)
 *   TORIRSSERVER_DEV=1   development mode: logins skip the password check
 *                       (also `--dev`; 0 turns the check back on in the
 *                       dev_torirsserver build). See torirs_server_auth.h.
 *   TORIRSSERVER_GATE=1  behind io_server's sign-in gate (also `--gate`):
 *                       WebSockets need its ticket, a web login made from
 *                       an invite (`--account invite`). torirs_server_auth.h.
 *   TORIRSSERVER_NAME=x  the name the control link's CTL_FACT_HELLO reports
 *   TORIRSSERVER_WORLD=x the name this world takes characters' leases under at
 *                       the account server (default "<host>:<port>");
 *                       unique per world. accountserver/account_server.h.
 *   TORIRS_ACCOUNT_SERVER=host:port  the account server a world shares
 *                       with other worlds; unset, a world that checks
 *                       passwords hosts one itself, on 127.0.0.1:8092.
 *
 * The listening port also carries the editor's CONTROL LINK: a connection
 * whose first byte is 0xED (torirs_server_control.h, docs/archive/2026-10/MAPED_IMPLEMENTATION.md
 * section 4) -- STATUS, RELOAD (scripts, server-pack groups, map squares,
 * spawns, and the client archives forwarded as CACHE_INVALIDATE), CHEAT,
 * SUBSCRIBE. Loopback only, or with the gate's ticket in its HELLO.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/proto/proto_adapt.h"
#include "torirs_server_debug.h"
#include "torirs_server.h"

#include "accountserver/account_client.h"
#include "accountserver/account_server.h"
#include "hiscoresserver/hiscores_client.h"
#include "service/service_auth.h"
#include "service/service_host.h"
#include "websiteserver/website_client.h"
#include "torirs_server_hiscoreslink.h"
#include "torirs_server_hiscoreslog.h"
#include "torirs_server_auth.h"
#include "torirs_server_boot.h"
#include "torirs_server_container.h"
#include "torirs_server_host.h"
#include "torirs_server_control.h"
#include "torirs_server_oauth.h"
#include "torirs_server_save.h"
#include "torirs_server_servcache.h"
#include "torirs_server_revconfig.h"
#include "torirs_server_session.h"
#include "torirs_server_shop.h"
#include "torirs_server_savefile.h"
#include "torirs_server_savemigrate.h"

#include <signal.h>

/* mingw-w64 has no POSIX socket headers at all (see src/service/http_server.c
 * and src/torirsserver/torirs_server_ws.c for the same split); Winsock2 replaces
 * sockets and select()'s error reporting. */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

/* Overridden by the `torirsserver-dev` build (43597) so a second instance can run
 * beside the default one. `src/build/torirsserver <port>` still wins over both. */
#ifndef TORIRSSERVER_DEFAULT_PORT
#define TORIRSSERVER_DEFAULT_PORT 43595
#endif

/* Development mode -- logins skip the password check -- unless asked
 * otherwise. The `torirsserver-dev`, `-alt` and `-bank` builds define it to 1;
 * a world others log into is the default binary, which checks. */
#ifndef TORIRSSERVER_DEFAULT_DEV
#define TORIRSSERVER_DEFAULT_DEV 0
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* perror() reads errno, which Winsock calls never set -- WSAGetLastError() is
 * the only place a Windows socket failure's real code shows up. */
static void
sock_perror(char const* msg)
{
#ifdef _WIN32
    fprintf(stderr, "%s: WSA error %d\n", msg, WSAGetLastError());
#else
    perror(msg);
#endif
}

/*
 * The last thing every run of this process does: ends what lives for the
 * process rather than for a world, then walks the groups for anything left.
 *
 * Not in ToriRSServer_BootFree, which the client's embedded server also calls:
 * there the packet codecs' pools are the client's too, and it is still decoding.
 */
static void
process_memory_end(void)
{
    /* The JS5 store opens on the first use of it, a script run's too. */
    ToriRSServer_SessionJs5Release();
    ProtoAdapt_FreePools();
    ToriMem_Shutdown();
}

/*
 * Everything a stop signal is allowed to do.
 *
 * A handler may only touch async-signal-safe things, and writing a save is
 * about as far from that as this program gets — it allocates, opens files and
 * walks the bank. So this sets the flag and returns, and the loop does the
 * work. See ToriRSServer_HostRequestShutdown.
 */
static void
on_stop_signal(int sig)
{
    (void)sig;
    ToriRSServer_HostRequestShutdown();
}

/*
 * `torirsserver --account ...`: the operator's side of the sign-in gate
 * (torirs_server_auth.h). Player accounts are the account server's
 * (accountserver/account_server.h); web logins and invites the website's
 * (websiteserver/website_users.h); whether a player is ranked the hiscores
 * server's (hiscoresserver/hiscores_server.h). Each is asked over signed
 * HTTP, so these commands need that server running. A world reads a record
 * at each login, so a change applies at the next one.
 * torirsctl (the deploy package's) is the friendly face of these.
 *
 * A password is never an argument (it would sit in `ps` and the shell's
 * history): `create`, `password` and `login` read it as one line of stdin.
 *
 *   --account create <name> [admin]   make a PLAYER account with that
 *                                     password; `admin` makes it staff
 *   --account password <name>         set a PLAYER account's password,
 *                                     keeping its admin flag and any link
 *   --account login <name>            make a web login for the gate
 *                                     outright, without an invite
 *   --account list                    every player account (admin, linked
 *                                     to) and every web login
 *   --account revoke <login>          delete a web login: it cannot sign in
 *                                     again (a ticket already issued lasts
 *                                     until it expires)
 *   --account invite [name]           print a one-time invite to make a web
 *                                     login for the gate; with a name only
 *                                     that name can redeem it
 *   --account admin <name> on|off     set or clear a PLAYER account's admin
 *                                     flag (staff: jmod crown, cheats); it
 *                                     takes effect at the next login, except
 *                                     on the hiscores, which drop or list the
 *                                     player at once
 *   --account record <name> on|off    record every session of a PLAYER account,
 *                                     both directions, to
 *                                     <saves>/recordings/<name>/ as RSProx
 *                                     .bin files (torirs_server_recording.h);
 *                                     from its next login
 *   --account unlink <name>           release a PLAYER account from the web
 *                                     login it is linked to: its own password
 *                                     signs it in again
 *   --account release <name>          take a character back from the world
 *                                     that has it, when that world is not
 *                                     coming back: it logs in from the player
 *                                     account server's save, and the world's
 *                                     own copy is refused if it ever returns
 *
 * TORIRSSERVER_GATE_URL (e.g. https://torirs.example.com) makes the invite a
 * whole link.
 */
/* One line of stdin, without its newline: the password `create`, `password`
 * and `login` take. 0 when there is none. */
static int
account_read_password(
    char* out,
    size_t cap)
{
    if( !fgets(out, (int)cap, stdin) )
        return 0;
    out[strcspn(out, "\r\n")] = '\0';
    return out[0] != '\0';
}

static const char*
account_create_problem(
    enum ToriRSServerCreateResult result,
    const char* problem)
{
    if( result == TORIRSSERVER_CREATE_EXISTS )
        return "that name has an account already";
    if( result == TORIRSSERVER_CREATE_WRITE_FAILED )
        return "the record could not be written";
    if( result == TORIRSSERVER_CREATE_UNAVAILABLE )
        return "the server did not answer (TORIRS_ACCOUNT_SERVER for a player account, "
               "TORIRS_WEBSITE_SERVER for a web login)";
    return problem ? problem : "refused";
}

static void
account_list_player(
    const struct AccountPlayerInfo* account,
    void* ctx)
{
    char where[ACCOUNT_WORLD_MAX + 16] = "";

    (void)ctx;
    if( account->world[0] )
        snprintf(where, sizeof(where), "  on %s", account->world);
    printf("  %-14s %-6s %-7s %s%s%s\n", account->key, account->admin ? "admin" : "",
           account->record ? "record" : "",
           account->linked > 0 ? "linked to " : account->linked < 0 ? "UNREADABLE RECORD" : "",
           account->linked > 0 ? account->owner : "", where);
}

/* What `--account` says when the account server is not there: the
 * records are its alone, so nothing is changed behind its back. */
static void
account_player_server_silent(void)
{
    fprintf(stderr, "torirsserver: the account server did not answer: start the world "
                    "(it hosts one) or account_server, or name it with TORIRS_ACCOUNT_SERVER\n");
}

static void
account_list_login(const char* key)
{
    printf("  %s\n", key);
}

/* 1 while this process serves the account server itself. */
static int g_hosting_account_server;

/* ToriRSServerDisplayNames' owner, answered by the account server: an
 * unanswered ask counts as held -- by nobody nameable -- so no name is handed
 * out that the registry has not agreed to. */
static int
display_name_owner_remote(
    const char* name,
    char* owner,
    size_t cap)
{
    int held = AccountClient_NameOwner(name, owner, cap);

    if( held < 0 )
    {
        owner[0] = '\0';
        return 1;
    }
    return held;
}

/* A world's name as a directory: letters, digits, '.', '-' and '_' kept,
 * everything else '_' ("host:43595" -> "host_43595"). */
static void
world_dir_name(
    const char* world,
    char* out,
    size_t cap)
{
    size_t n = 0;

    for( ; *world && n + 1 < cap; world++ )
    {
        char ch = *world;

        out[n++] = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                           ch == '.' || ch == '-' || ch == '_'
                       ? ch
                       : '_';
    }
    out[n] = '\0';
    /* "." and ".." are not names. */
    if( strcmp(out, ".") == 0 || strcmp(out, "..") == 0 )
        snprintf(out, cap, "%s", "world");
}

/*
 * A world that checks passwords takes every character and its save from the
 * account server (accountserver/account_server.h): the one named by
 * TORIRS_ACCOUNT_SERVER, or -- when it names none -- one hosted in this
 * process, whose /svc/account is served from a thread here (port
 * ACCOUNT_SERVER_PORT) for the website and `--account` beside it. 0 when it
 * cannot have one: a second world that names none finds the saves directory
 * locked, and must not lock characters in a table of its own.
 */
static int
account_server_boot(
    struct ToriRSServer* srv,
    int port)
{
    static const struct ToriRSServerOAuthAccounts accounts = {
        AccountClient_Auth,
        AccountClient_ManagedBy,
        AccountClient_LinkVerify,
    };
    static const struct ToriRSServerDisplayNames names = {
        display_name_owner_remote,
        AccountClient_NameClaim,
        AccountClient_NameRelease,
    };
    static char held_dir[1024];
    const char* world = getenv("TORIRSSERVER_WORLD");
    char dir_name[ACCOUNT_WORLD_MAX];
    char probe[1100];
    uint8_t boot[ACCOUNT_BOOT_HEX / 2];

    assert(srv);
    ServiceAuth_Load();
    if( world && world[0] )
        snprintf(srv->player_world, sizeof(srv->player_world), "%s", world);
    else
    {
        char host[48] = "";

        if( gethostname(host, sizeof(host)) != 0 || !host[0] )
            snprintf(host, sizeof(host), "%s", "localhost");
        host[sizeof(host) - 1] = '\0';
        snprintf(srv->player_world, sizeof(srv->player_world), "%s:%d", host, port);
    }
    if( AccountClient_RemoteNamed() )
        fprintf(stderr, "torirsserver: player accounts and leases from %s, as world %s\n",
                getenv("TORIRS_ACCOUNT_SERVER"), srv->player_world);
    else
    {
        /* The saves directory's lock first: a second world on these saves
         * must be refused before it touches the lease journal. */
        if( !AccountServer_Open() )
        {
            fprintf(stderr, "torirsserver: an account server already has this saves "
                            "directory. Worlds that share one share that server: set "
                            "TORIRS_ACCOUNT_SERVER=127.0.0.1:%d and a distinct TORIRSSERVER_WORLD "
                            "on each\n",
                    ACCOUNT_SERVER_PORT);
            return 0;
        }
        ServiceHost_Add("/svc/account", AccountServer_Handle, NULL);
        if( !ServiceHost_StartThread(1, ACCOUNT_SERVER_PORT) )
        {
            fprintf(stderr,
                    "torirsserver: 127.0.0.1:%d is taken (another account server?). Worlds that "
                    "share a saves directory share one: set TORIRS_ACCOUNT_SERVER=127.0.0.1:%d "
                    "and a distinct TORIRSSERVER_WORLD on each\n",
                    ACCOUNT_SERVER_PORT, ACCOUNT_SERVER_PORT);
            AccountServer_Close();
            return 0;
        }
        AccountClient_SetLocal(AccountServer_Handle);
        g_hosting_account_server = 1;
        fprintf(stderr, "torirsserver: hosting the account server (/svc/account on 127.0.0.1:%d), "
                        "as world %s\n",
                ACCOUNT_SERVER_PORT, srv->player_world);
    }
    ToriRSServer_OAuthUseAccounts(&accounts);
    ToriRSServer_DisplayNamesUse(&names);
    srv->login_is_staff = AccountClient_LoginIsStaff;
    ToriRSServer_AuthRandom(boot, sizeof(boot));
    ToriRSServer_AuthHex(boot, sizeof(boot), srv->player_boot);
    /*
     * The saves of the characters this world has: written here while they
     * play, handed back at their logouts, and found here again after a crash
     * (the host's start returns them). Never `<saves>/<name>.ini`, which is
     * the account server's copy.
     */
    world_dir_name(srv->player_world, dir_name, sizeof(dir_name));
    snprintf(held_dir, sizeof(held_dir), "%s/worlds/%s", ToriRSServer_SaveDir(), dir_name);
    snprintf(probe, sizeof(probe), "%s/.held", held_dir);
    ToriRSServer_SaveMkdirParent(probe);
    ToriRSServer_SaveSetCharacterDir(held_dir);
    fprintf(stderr, "torirsserver: the saves of the characters this world has are kept in %s\n",
            held_dir);
    return 1;
}

static void
account_server_shutdown(void)
{
    if( !g_hosting_account_server )
        return;
    ServiceHost_StopThread();
    AccountClient_SetLocal(NULL);
    AccountServer_Close();
    g_hosting_account_server = 0;
}

static int
account_command(
    int argc,
    char** argv)
{
    char password[128];

    /* Every server it asks takes only signed requests. */
    ServiceAuth_Load();

    if( (argc == 4 || argc == 5) && strcmp(argv[2], "create") == 0 &&
        (argc == 4 || strcmp(argv[4], "admin") == 0) )
    {
        const char* problem = NULL;
        enum ToriRSServerCreateResult result;

        if( !account_read_password(password, sizeof(password)) )
        {
            fprintf(stderr, "torirsserver: give the password as one line on stdin\n");
            return 1;
        }
        result = AccountClient_Create(argv[3], password, argc == 5, &problem);
        memset(password, 0, sizeof(password));
        if( result != TORIRSSERVER_CREATE_OK )
        {
            fprintf(stderr, "torirsserver: '%s': %s\n", argv[3],
                    account_create_problem(result, problem));
            return 1;
        }
        /* A character saved before its account was made may already be on
         * the hiscores: staff come off them now. */
        if( argc == 5 && HiscoresClient_SetRanked(argv[3], 0) < 0 )
            fprintf(stderr, "torirsserver: the hiscores server did not answer; the hiscores "
                            "drop '%s' at its next login\n", argv[3]);
        fprintf(stderr, "torirsserver: player account '%s' created%s\n", argv[3],
                argc == 5 ? " as an admin (staff)" : "");
        return 0;
    }
    if( argc == 4 && strcmp(argv[2], "password") == 0 )
    {
        const char* problem = NULL;
        int written;

        if( !account_read_password(password, sizeof(password)) )
        {
            fprintf(stderr, "torirsserver: give the password as one line on stdin\n");
            return 1;
        }
        written = AccountClient_SetPassword(argv[3], password, &problem);
        memset(password, 0, sizeof(password));
        if( !written )
        {
            fprintf(stderr, "torirsserver: '%s': %s\n", argv[3], problem);
            return 1;
        }
        fprintf(stderr, "torirsserver: '%s' has a new password\n", argv[3]);
        return 0;
    }
    if( argc == 4 && strcmp(argv[2], "login") == 0 )
    {
        const char* problem = NULL;
        enum ToriRSServerCreateResult result;

        if( !account_read_password(password, sizeof(password)) )
        {
            fprintf(stderr, "torirsserver: give the password as one line on stdin\n");
            return 1;
        }
        result = WebsiteClient_GateLoginCreate(argv[3], password, &problem);
        memset(password, 0, sizeof(password));
        if( result != TORIRSSERVER_CREATE_OK )
        {
            fprintf(stderr, "torirsserver: '%s': %s\n", argv[3],
                    account_create_problem(result, problem));
            return 1;
        }
        fprintf(stderr, "torirsserver: web login '%s' created\n", argv[3]);
        return 0;
    }
    if( argc == 3 && strcmp(argv[2], "list") == 0 )
    {
        printf("player accounts (the account server):\n");
        if( AccountClient_Each("", account_list_player, NULL) < 0 )
        {
            account_player_server_silent();
            return 1;
        }
        printf("web logins (the website server):\n");
        if( WebsiteClient_GateLoginEach(account_list_login) < 0 )
        {
            fprintf(stderr, "torirsserver: the website server did not answer (TORIRS_WEBSITE_SERVER)\n");
            return 1;
        }
        return 0;
    }
    if( argc == 4 && strcmp(argv[2], "revoke") == 0 )
    {
        int revoked = WebsiteClient_GateLoginRevoke(argv[3]);

        if( revoked <= 0 )
        {
            fprintf(stderr, "torirsserver: %s '%s'\n",
                    revoked < 0 ? "the website server did not answer; not revoked:"
                                : "there is no web login",
                    argv[3]);
            return 1;
        }
        fprintf(stderr, "torirsserver: web login '%s' revoked\n", argv[3]);
        return 0;
    }
    if( argc >= 3 && argc <= 4 && strcmp(argv[2], "invite") == 0 )
    {
        char code[TORIRSSERVER_INVITE_CODE_BYTES * 2 + 1];
        const char* name = argc == 4 ? argv[3] : NULL;
        const char* base = getenv("TORIRSSERVER_GATE_URL");

        if( name && ToriRSServer_AuthNameProblem(name) )
        {
            fprintf(stderr, "torirsserver: '%s': %s\n", name, ToriRSServer_AuthNameProblem(name));
            return 1;
        }
        if( WebsiteClient_InviteCreate(name, code) < 0 )
        {
            fprintf(stderr, "torirsserver: the website server did not answer; no invite\n");
            return 1;
        }
        printf("%s/invite/%s\n", base ? base : "", code);
        fprintf(stderr, "torirsserver: web login invite for %s\n",
                name ? name : "a name of the visitor's choosing");
        return 0;
    }
    if( argc == 5 && strcmp(argv[2], "admin") == 0 &&
        (strcmp(argv[4], "on") == 0 || strcmp(argv[4], "off") == 0) )
    {
        int admin = strcmp(argv[4], "on") == 0;

        if( !AccountClient_SetAdmin(argv[3], admin) )
        {
            fprintf(stderr, "torirsserver: '%s': no usable player account record, or the "
                            "account server did not answer\n",
                    argv[3]);
            return 1;
        }
        /* The hiscores now, not at the next login: staff are not ranked. */
        if( HiscoresClient_SetRanked(argv[3], !admin) < 0 )
            fprintf(stderr, "torirsserver: the hiscores server did not answer; the hiscores "
                            "take it at '%s''s next login\n", argv[3]);
        fprintf(stderr, "torirsserver: '%s' admin %s\n", argv[3], admin ? "on" : "off");
        return 0;
    }
    /* Recording: every packet of the account's sessions, both ways, to
     * <saves>/recordings/<name>/ (torirs_server_recording.h), from its next
     * login. The gate's /admin/recordings plays them back. */
    if( argc == 5 && strcmp(argv[2], "record") == 0 &&
        (strcmp(argv[4], "on") == 0 || strcmp(argv[4], "off") == 0) )
    {
        int record = strcmp(argv[4], "on") == 0;

        if( !AccountClient_SetRecorded(argv[3], record) )
        {
            fprintf(stderr, "torirsserver: '%s': no usable player account record, or the "
                            "account server did not answer\n",
                    argv[3]);
            return 1;
        }
        fprintf(stderr, "torirsserver: '%s' recording %s (from the next login)\n", argv[3],
                record ? "on" : "off");
        return 0;
    }
    if( argc == 4 && strcmp(argv[2], "release") == 0 )
    {
        char world[ACCOUNT_WORLD_MAX];
        int revoked = AccountClient_Revoke(argv[3], world, sizeof(world));

        if( revoked < 0 )
        {
            account_player_server_silent();
            return 1;
        }
        if( revoked == 0 )
        {
            fprintf(stderr, "torirsserver: no world has '%s'\n", argv[3]);
            return 1;
        }
        fprintf(stderr, "torirsserver: '%s' taken back from %s; it logs in from the player account "
                        "server's save, and that world's copy is refused when it comes back\n",
                argv[3], world);
        return 0;
    }
    if( argc == 4 && strcmp(argv[2], "unlink") == 0 )
    {
        char owner[64];
        int managed = AccountClient_ManagedBy(argv[3], owner, sizeof(owner));

        if( managed != 1 )
        {
            if( managed < 0 )
                fprintf(stderr, "torirsserver: '%s': the record is unreadable, or the player "
                                "account server did not answer\n",
                        argv[3]);
            else
                fprintf(stderr, "torirsserver: '%s' is not linked to a web login\n", argv[3]);
            return 1;
        }
        if( !AccountClient_Unlink(argv[3]) )
            return 1;
        fprintf(stderr, "torirsserver: '%s' unlinked from '%s'; its password signs it in again\n",
                argv[3], owner);
        return 0;
    }
    return 2;
}

int
main(
    int argc,
    char** argv)
{
    static struct ToriRSServer srv; /* ~200 KB of player state — not on the stack */
    struct ToriRSServerBootConfig config;
    /* --selftest: run the game logic with no socket and exit. Detected before
     * the port parse because atoi("--selftest") is 0. */
    int selftest = argc > 1 && strcmp(argv[1], "--selftest") == 0;
    /* --botrun: a party of sessionless bots driven by an agent process, no
     * socket (torirs_server_botrun.c). Also before the port parse. */
    int botrun = argc > 1 && strcmp(argv[1], "--botrun") == 0;
    /* --scriptrun: the same sessionless bots, each running a quest-driver test
     * script on a Lua state inside this process (torirs_server_scriptrun.c). */
    int scriptrun = argc > 1 && strcmp(argv[1], "--scriptrun") == 0;
    /* --check-world: load the world (the server cache and its client pair, as
     * a boot does), report, and exit non-zero on any content error -- an
     * engine name the world neither has nor states the feature of absent
     * among them. A world's build runs it (make torirsserver-servcache-world). */
    int check_world = argc > 1 && strcmp(argv[1], "--check-world") == 0;
    /* --migrate-saves / --compare-saves: the one-shot rewrite of id-form
     * saves by name, no socket (torirs_server_savemigrate.c). */
    int migrate = argc > 1 && (strcmp(argv[1], "--migrate-saves") == 0 ||
                               strcmp(argv[1], "--compare-saves") == 0);
    if( migrate )
    {
        /* Arguments, the marker that says there is nothing to do, and a
         * scratch TORIRSSERVER_SAVES: before anything boots. */
        int early = ToriRSServer_SaveMigratePrepare(argc, argv);

        if( early >= 0 )
            return early;
    }
    if( argc > 1 && strcmp(argv[1], "--account") == 0 )
    {
        int status = account_command(argc, argv);

        if( status == 2 )
            fprintf(stderr, "usage: %s --account create <name> [admin]   (password on stdin)\n"
                            "       %s --account password <name>         (password on stdin)\n"
                            "       %s --account login <name>            (password on stdin)\n"
                            "       %s --account list\n"
                            "       %s --account revoke <login>\n"
                            "       %s --account invite [name]\n"
                            "       %s --account admin <name> on|off\n"
                            "       %s --account record <name> on|off\n"
                            "       %s --account unlink <name>\n"
                            "       %s --account release <name>      (from a world that is not "
                            "coming back)\n",
                    argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0],
                    argv[0], argv[0]);
        return status;
    }
    /* A leading flag is not a port: `torirsserver --dev` must not atoi to 0
     * and bind wherever the kernel likes. */
    int port = (argc > 1 && strncmp(argv[1], "--", 2) != 0) ? atoi(argv[1]) : TORIRSSERVER_DEFAULT_PORT;
    int listener = -1;
    int reuse = 1;
    /* What the startup line reports, so it names where the socket actually
     * went rather than where it used to go. @see TORIRSSERVER_BIND below. */
    char const* bind_host = "127.0.0.1";
    int status;
    struct sockaddr_in addr;
    /*
     * Which revision's bytes to write. `--rev <name>` beats TORIRSSERVER_REV beats
     * the default, which is osrs230 — so every existing manifest, script and
     * test keeps its behaviour by saying nothing. See torirs_server_wire.h.
     */
    char const* rev_name = getenv("TORIRSSERVER_REV");
    const struct ToriRSServerWire* wire;

    /* Before anything allocates: the arena mode and site tracking fix every
     * block's layout (src/mem/torirs_mem.h). */
    ToriMem_Init();
    /* Every library the server links allocates from its lib:* group; server
     * code that frees rscache's output names lib:rscache
     * (src/mem/torirs_mem_libs.h). */
    ToriMem_InstallBZip();
    ToriMem_InstallRSProt();
    ToriMem_InstallRSCache();

    char const* rev_from = rev_name ? "TORIRSSERVER_REV" : NULL;

    for( int i = 1; i < argc - 1; i++ )
        if( strcmp(argv[i], "--rev") == 0 )
        {
            rev_name = argv[i + 1];
            rev_from = "--rev";
        }

    /* The server revconfig (TORIRSSERVER_SERVER_REVCONFIG): read before
     * anything else, because it states the wire. Unset, nothing changes. */
    if( !ToriRSServer_RevconfigBoot() )
        return 1;
    if( ToriRSServer_Revconfig() )
    {
        const struct ToriRSServerRevconfig* rc = ToriRSServer_Revconfig();

        /* Its wire beats --rev / TORIRSSERVER_REV; the boot checked the name. */
        wire = ToriRSServer_WireByName(rc->wire);
        assert(wire);
        if( selftest || botrun || scriptrun )
            fprintf(stderr,
                    "torirsserver: the server revconfig's wire %s is the listening world's; %s "
                    "chooses the wire it tests itself\n",
                    rc->wire, selftest ? "--selftest" : botrun ? "--botrun" : "--scriptrun");
        else if( !rev_name )
            fprintf(stderr, "torirsserver: wire %s from %s [server]\n", rc->wire, rc->path);
        else
            fprintf(stderr, "torirsserver: wire %s from %s [server]%s%s%s\n", rc->wire, rc->path,
                    strcmp(rev_name, rc->wire) == 0 ? " (" : " (it beats ", rev_from,
                    strcmp(rev_name, rc->wire) == 0 ? " says the same)" : ")");
        if( rev_name && strcmp(rev_name, rc->wire) != 0 && !selftest && !botrun && !scriptrun )
            fprintf(stderr, "torirsserver:   %s %s is not used\n", rev_from, rev_name);
    }
    else
    {
        wire = rev_name ? ToriRSServer_WireByName(rev_name) : ToriRSServer_WireDefault();
        if( !wire )
        {
            fprintf(stderr, "torirsserver: unknown --rev '%s' (osrs1, osrs230, osrs239, osrs241, osrs242, osrs243)\n", rev_name);
            return 1;
        }
    }
    /*
     * A revision-1 wire serves the revision-1 cache's client, so a world that
     * did not say which cache revision it reads is reading that one. Stated
     * rather than silent: the default (243) profile would misread cache.osrs1
     * from its first config record.
     */
    if( wire->revision == 1 && !getenv("TORIRSSERVER_CACHE_REVISION") )
    {
#ifdef _WIN32
        _putenv("TORIRSSERVER_CACHE_REVISION=1");
#else
        setenv("TORIRSSERVER_CACHE_REVISION", "1", 1);
#endif
        fprintf(stderr, "torirsserver: wire osrs1 -> TORIRSSERVER_CACHE_REVISION=1\n");
    }

    /*
     * A client that walks away mid-write must not take the server with it.
     *
     * This mattered little while every packet was a few hundred bytes and a
     * dead socket surfaced as a -1 from send(). It matters now that the same
     * port serves JS5: a cache download is megabytes written in a tight loop,
     * so a client that closes its update connection the moment it has what it
     * wants — which is the normal way that connection ends — lands SIGPIPE in
     * the middle of a write and killed the process. Exit code 141 is what that
     * looks like from outside, and it looks exactly like a crash.
     *
     * Windows sockets never raise SIGPIPE at all -- send() just returns an
     * error -- and mingw only declares the macro behind #ifdef _POSIX, which
     * this build does not define.
     *
     * SIGCHLD went with the fork: JS5 is served in the host's loop now, so
     * there is no child to reap.
     */
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif

    /*
     * A stop must save the people who are online.
     *
     * The only path that writes a player save is a logout, so until this was
     * here every SIGTERM threw away whatever every logged-in player had done
     * since they arrived — a container restart, a `docker stop`, a supervisor
     * swap, Ctrl-C. The handler does nothing but set a flag;
     * `ToriRSServer_HostRun` sees it at the top of its next pass and runs the
     * real logout for every connection, which is what saves them.
     *
     * SIGINT is in for Ctrl-C at a terminal. SIGHUP is not: it arrives when a
     * terminal goes away, which for a server started from an ssh session is
     * routine and is not a request to stop.
     */
    /* Not for the migration: it has no host loop to see the flag, and every
     * step it takes is a rename, so a stop may simply end it. */
    if( !migrate )
        signal(SIGTERM, on_stop_signal);
#ifdef SIGBREAK
    /* Windows: torirsd's stop (CTRL_BREAK to the server's process group). */
    if( !migrate )
        signal(SIGBREAK, on_stop_signal);
#endif
    if( !migrate )
        signal(SIGINT, on_stop_signal);
    /* The controlled restart (CTL_RESTART) stops the server the way a
     * SIGTERM does: the logout phase, which saves everyone. */
    if( !migrate )
        ToriRSServer_ControlSetStop(ToriRSServer_HostRequestShutdown);

#ifdef _WIN32
    {
        WSADATA wsa_data;
        if( WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0 )
        {
            fprintf(stderr, "WSAStartup failed\n");
            return 1;
        }
    }
#endif

    ToriRSServer_BootDefaults(&config);

    /*
     * Bind and listen *before* the loaders, not after. They take over a second
     * to read the cache and the content tree, and a client launched alongside
     * this process (run-live.sh starts both) dials the port well inside that
     * window. A socket that is listening but not yet accepting parks the
     * connection in the backlog until the loop below reaches accept(); a socket
     * that does not exist yet answers RST, and the client's connect is a
     * one-shot — a refusal is terminal, so the whole session comes up with no
     * world and only the cache-configured interface drawn.
     *
     * A bind failure still means "someone else holds this port", and now says so
     * a second sooner, which is what run-live.sh's already-running check reads.
     */
    if( !selftest && !botrun && !scriptrun && !migrate && !check_world )
    {
        listener = (int)socket(AF_INET, SOCK_STREAM, 0);
        if( listener < 0 )
        {
            sock_perror("socket");
#ifdef _WIN32
            WSACleanup();
#endif
            return 1;
        }
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, (char*)&reuse, sizeof(reuse));
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        /*
         * Loopback by default, and that default is deliberate: this is a
         * development server first -- one that checks passwords only outside
         * development mode -- and one that silently accepted connections from
         * the network the moment it started would be a much worse default
         * than one that has to be asked.
         *
         * TORIRSSERVER_BIND asks. It exists because "the client and the server
         * are on the same machine" stopped being true: the Android lane
         * (docs/archive/2026-08/android_architecture.md) runs the client on a phone, which
         * cannot reach another host's loopback by any means. Without this the
         * only ways to connect a real device were a USB port-forward or a TCP
         * relay -- both of which are workarounds for a one-line limitation.
         *
         *   TORIRSSERVER_BIND=0.0.0.0     every interface
         *   TORIRSSERVER_BIND=192.168.1.5 one interface
         *   unset                          127.0.0.1, as before
         */
        {
            char const* bind_env = getenv("TORIRSSERVER_BIND");
            if( bind_env && bind_env[0] )
            {
                if( strcmp(bind_env, "0.0.0.0") == 0 )
                {
                    addr.sin_addr.s_addr = htonl(INADDR_ANY);
                }
                else if( inet_pton(AF_INET, bind_env, &addr.sin_addr) != 1 )
                {
                    /* A misspelled address must not silently fall back to
                     * loopback: the whole point of setting it is to be
                     * reachable, and a server listening somewhere other than
                     * where it was told is the failure this refuses to hide. */
                    fprintf(stderr,
                            "torirsserver: TORIRSSERVER_BIND='%s' is not an IPv4 address\n",
                            bind_env);
#ifdef _WIN32
                    WSACleanup();
#endif
                    return 1;
                }
                bind_host = bind_env;
            }
            else
            {
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            }
        }
        addr.sin_port = htons((uint16_t)port);
        if( bind(listener, (struct sockaddr*)&addr, sizeof(addr)) != 0 )
        {
            sock_perror("bind");
#ifdef _WIN32
            WSACleanup();
#endif
            return 1;
        }
        /*
         * A backlog of one was right while the server drained the queue by
         * serving a connection to completion. It is wrong now for the reason
         * the rest of this change exists: a client opens JS5 and its game
         * socket back to back, several clients arrive together when a world
         * comes up, and a connection that does not fit in the backlog is
         * refused by the kernel before this process ever sees it. A world of
         * TORIRSSERVER_PLAYER_MAX players reconnecting after a restart is
         * thousands at once, so the backlog is the system's largest.
         */
        listen(listener, SOMAXCONN);
    }

    /* No server pack, or a stale one: the message names the command that
     * builds it, and the world does not start on half a content load. */
    /* Booted from a server cache, the JS5 store is opened while the boot holds
     * the cache pair's locks, and pinned to it (torirs_server_servcache.h). */
    ToriRSServer_ServCacheSetClientOpener(ToriRSServer_SessionJs5OpenPinned);
    {
        int const loaded = ToriRSServer_BootLoad(&config);

        if( loaded == TORIRSSERVER_BOOT_NO_PACK )
        {
            ToriRSServer_BootFree();
            return 1;
        }
        if( check_world )
        {
            /* `--name <kind>:<name>` (repeatable): the booted world names that
             * record, both ways -- the name gives an id, and the id gives the
             * name back. A real branch: the package is built -DNDEBUG. */
            int missing = 0;

            for( int i = 2; i + 1 < argc; i++ )
            {
                char const* spec;
                char const* colon;
                int found_kind = -1;

                if( strcmp(argv[i], "--name") != 0 )
                    continue;
                spec = argv[++i];
                colon = strchr(spec, ':');
                for( int kind = 0; colon && kind < TORIRSSERVER_PACK_COUNT; kind++ )
                {
                    char const* kind_name = ToriRSServer_ContentPackName((enum ToriRSServerPackKind)kind);

                    if( kind_name && strlen(kind_name) == (size_t)(colon - spec)
                        && strncmp(kind_name, spec, (size_t)(colon - spec)) == 0 )
                        found_kind = kind;
                }
                if( found_kind < 0 )
                {
                    fprintf(stderr, "torirsserver: --check-world --name %s: not <kind>:<name>\n", spec);
                    missing++;
                    continue;
                }
                {
                    enum ToriRSServerPackKind const kind = (enum ToriRSServerPackKind)found_kind;
                    int const id = ToriRSServer_ContentSymbol(kind, colon + 1);
                    char const* back = id >= 0 ? ToriRSServer_ContentSymbolName(kind, id) : NULL;
                    int const ok = id >= 0 && back && strcmp(back, colon + 1) == 0;

                    fprintf(stderr, "torirsserver: --check-world: %s %s -> %d -> %s%s\n",
                        ToriRSServer_ContentPackName(kind), colon + 1, id, back ? back : "(none)",
                        ok ? "" : "  MISSING");
                    missing += !ok;
                }
            }
            fprintf(stderr, "torirsserver: --check-world: %d content error(s), %d name(s) missing\n", loaded,
                missing);
            ToriRSServer_BootFree();
            return loaded || missing ? 1 : 0;
        }
    }

    if( selftest )
    {
        int failures = ToriRSServer_WorldSelftest();
        ToriRSServer_BootFree();
        process_memory_end();
        return failures ? 1 : 0;
    }

    /*
     * The world's server struct, set up once for the process.
     *
     * This used to be per connection — `serve()` memset it on every accept and
     * re-seeded the shops — which was the honest thing to do while one
     * connection *was* the world. It is boot now: the world outlives any one
     * session, so anything reset per connection would be a mid-session reset
     * for everybody else.
     */
    srv.verbose = getenv("TORIRSSERVER_VERBOSE") != NULL;
    srv.familiar_singles_assist = ToriRSServer_FlagDefaultOn("TORIRSSERVER_FAMILIAR_SINGLES");
    srv.members_world = ToriRSServer_FlagDefaultOn("TORIRSSERVER_MEMBERS_WORLD");
    ToriRSServer_WorldEventsFromEnv(&srv);
    /* The wire the server cache's wide set names: osrs243's derived revision
     * for that set (docs/PACK_REVCONFIG.md, "Wide ids on the client"). */
    wire = ToriRSServer_BootWire(wire);
    if( !wire )
        return 1;
    srv.wire = wire;
    /* The logout phase's clocks, now rather than at the first login: a bad
     * revconfig [logout] stops the boot, not a player's login. The selftest,
     * --botrun and --scriptrun choose their own wire and load at WorldInit. */
    if( !selftest && !botrun && !scriptrun && !migrate )
        ToriRSServer_LogoutClocksLoad(&srv);
    {
        /* `--dev` beats TORIRSSERVER_DEV beats the build's default. */
        char const* dev_env = getenv("TORIRSSERVER_DEV");
        int dev = TORIRSSERVER_DEFAULT_DEV;

        if( dev_env && dev_env[0] )
            dev = ToriRSServer_FlagDefaultOn("TORIRSSERVER_DEV");
        for( int i = 1; i < argc; i++ )
            if( strcmp(argv[i], "--dev") == 0 )
                dev = 1;
        srv.check_passwords = !dev;
        srv.idle_logout_off = dev && !selftest && !botrun && !scriptrun && !migrate;
        srv.logout_on_disconnect = srv.idle_logout_off;
        if( !selftest && !botrun && !scriptrun && !migrate )
            fprintf(stderr, "torirsserver: %s\n",
                    dev ? "development mode: logins do not check passwords"
                        : "logins check passwords (accounts in <saves>/accounts/)");
        /* A world whose accounts mean something reports to the hiscores
         * server (torirs_server_hiscoreslink.h): queued by the world, spooled
         * and sent by the host, never waited for. */
        if( srv.check_passwords && !selftest && !botrun && !scriptrun && !migrate )
        {
            srv.hiscores_log = ToriRSServer_HiscoresLogCreate();
            srv.hiscores_link = ToriRSServer_HiscoresLinkOpen();
            if( !account_server_boot(&srv, port) )
                return 1;
        }
    }
    {
        /* `--gate` or TORIRSSERVER_GATE=1: behind io_server's sign-in gate
         * (torirs_server_auth.h). Meaningless without passwords -- the gate's
         * ticket names an account, and a development server has none -- so the
         * two together are refused rather than half-honoured. */
        char const* gate_env = getenv("TORIRSSERVER_GATE");
        int gate = gate_env && gate_env[0] && strcmp(gate_env, "0") != 0;

        for( int i = 1; i < argc; i++ )
            if( strcmp(argv[i], "--gate") == 0 )
                gate = 1;
        if( gate && !selftest && !botrun && !scriptrun && !migrate )
        {
            if( !srv.check_passwords )
            {
                fprintf(stderr, "torirsserver: --gate needs passwords; drop --dev / TORIRSSERVER_DEV\n");
                return 1;
            }
            ToriRSServer_GateKeyLoad();
            srv.gate = 1;
            fprintf(stderr, "torirsserver: behind the sign-in gate: WebSockets need its cookie, "
                            "raw TCP is refused, only staff may cheat\n");
        }
    }
    /* Shop definitions are global (ToriRSServer_ContentLoad populated them);
     * seeding their containers is per-server-instance, so it happens once the
     * boot that defined them has run. */
    ToriRSServer_ShopSeed(&srv);

    /* The world's cache, once, for the life of the process: every module that
     * reads map squares, fonts or configs reads them through srv.cache. */
    ToriRSServer_CacheOpen(&srv, config.cache_dir);

    /*
     * Compile-check and load the script pack now, not at first login.
     *
     * `ToriRSServer_ScriptsLoad` is idempotent (`scripts_ok`), so the login path can
     * still call it and this is purely a matter of *when* the cost is paid. It
     * used to be paid by the first player: the login response had already gone
     * out, so every second spent here was a second the client spent on
     * "Connecting to server..." with nothing to attribute it to at either end.
     * Boot is the honest place — the server is not claiming to be ready yet.
     */
    ToriRSServer_ScriptsLoad(&srv, config.script_dir);

    {
        /* `--debug-port N` or TORIRSSERVER_DEBUG_PORT: the script debugger's
         * DAP listener, loopback only (docs/SCRIPT_DEBUGGER.md). Off unless
         * asked for. */
        char const* debug_env = getenv("TORIRSSERVER_DEBUG_PORT");
        int debug_port = debug_env && debug_env[0] ? atoi(debug_env) : 0;
        /* `--debug-token T` or TORIRSSERVER_DEBUG_TOKEN: a client must name
         * it in attach. Loopback keeps other machines out; this keeps out
         * the other accounts on this one. */
        char const* debug_token = getenv("TORIRSSERVER_DEBUG_TOKEN");

        for( int i = 1; i + 1 < argc; i++ )
        {
            if( strcmp(argv[i], "--debug-port") == 0 )
                debug_port = atoi(argv[i + 1]);
            if( strcmp(argv[i], "--debug-token") == 0 )
                debug_token = argv[i + 1];
        }
        if( debug_token && strlen(debug_token) >= 127 )
        {
            fprintf(stderr, "torirsserver: --debug-token: at most 126 characters\n");
            debug_token = NULL;
            debug_port = 0;
        }
        if( debug_port > 0 && !selftest && !botrun && !scriptrun && !migrate )
        {
            if( !srv.scripts_ok )
                fprintf(stderr, "torirsserver: --debug-port: no scripts loaded, nothing to debug\n");
            else
                ToriRSServer_DebugOpen(&srv, debug_port, debug_token);
        }
    }

    if( botrun )
    {
        status = ToriRSServer_BotRun(&srv, &config, argc, argv);
        /* The run's players are never logged out; their banks and containers
         * (and the seeded shops) go here, as the socket host's do below. */
        ToriRSServer_BankShutdown(&srv);
        ToriRSServer_ContainerShutdown(&srv);
        ToriRSServer_ScriptsFree(&srv);
        ToriRSServer_WorldShutdown(&srv);
        ToriRSServer_CacheClose(&srv);
        ToriRSServer_BootFree();
        process_memory_end();
        return status;
    }
    if( migrate )
    {
        status = ToriRSServer_SaveMigrateRun(&srv, &config);
        ToriRSServer_BankShutdown(&srv);
        ToriRSServer_ContainerShutdown(&srv);
        ToriRSServer_ScriptsFree(&srv);
        ToriRSServer_WorldShutdown(&srv);
        ToriRSServer_CacheClose(&srv);
        ToriRSServer_BootFree();
        process_memory_end();
        return status;
    }
    if( scriptrun )
    {
        status = ToriRSServer_ScriptRun(&srv, &config, argc, argv);
        /* The run's players are never logged out; their banks and containers
         * (and the seeded shops) go here, as the socket host's do below. */
        ToriRSServer_BankShutdown(&srv);
        ToriRSServer_ContainerShutdown(&srv);
        ToriRSServer_ScriptsFree(&srv);
        ToriRSServer_WorldShutdown(&srv);
        ToriRSServer_CacheClose(&srv);
        ToriRSServer_BootFree();
        process_memory_end();
        return status;
    }

    /* Listening since before the loaders ran; this is where it starts accepting. */
    fprintf(stderr,
            "torirsserver: listening on %s:%d, wire %s (home %d,%d — zone %d,%d), "
            "up to %d players\n",
            bind_host, port, wire->name, config.home_x, config.home_z,
            ToriRSServer_BootZone(config.home_x), ToriRSServer_BootZone(config.home_z),
            TORIRSSERVER_PLAYER_MAX);

    status = ToriRSServer_HostRun(&srv, &config, listener);
    /* Before the scripts go: it lets every held script run on. */
    ToriRSServer_DebugClose(&srv);
    /* After the host: its last logouts released their leases through it. */
    account_server_shutdown();

    ToriRSServer_HiscoresLinkClose(srv.hiscores_link);
    srv.hiscores_link = NULL;
    ToriRSServer_HiscoresLogFree(srv.hiscores_log);
    srv.hiscores_log = NULL;
    ToriRSServer_BankShutdown(&srv);
    ToriRSServer_ContainerShutdown(&srv);
    ToriRSServer_ScriptsFree(&srv);
    ToriRSServer_WorldShutdown(&srv);
    ToriRSServer_CacheClose(&srv);
    ToriRSServer_BootFree();
    close(listener);
#ifdef _WIN32
    WSACleanup();
#endif
    process_memory_end();
    return status;
}
