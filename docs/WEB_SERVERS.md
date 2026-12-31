# The servers

> Build them together: `make -C src servers` (the IO server, the website,
> `js5_server`, the account and hiscores servers, and `torirsd`, which starts
> them; `torirsserver` is its own target). Both web targets (`web`,
> `web-debug`) depend on it, so a build that produces the module also produces
> the processes that feed it.

A desktop client opens a cache directory and a socket. A browser tab can do
neither. The cache moves into the browser -- one record per archive in
IndexedDB, filled on demand by a *producer* that speaks the cache's own
protocol -- and everything the tab cannot reach directly is answered by a
native process.

```
              ┌────────────────── the browser tab ──────────────────┐
              │ index.html ── torirs_host.js ── torirs.wasm         │
              │       torirs_hostio.js  (files, boot, one archive)  │
              │       torirs_idb.js     (IndexedDB: groups/files)   │
              │       torirs_js5.js     torirs_ondemand.js          │
              └──────┬───────────────────┬────────────────┬─────────┘
   GET /             │        JS5 over   │     emscripten │  game
   GET /boot/<path>  │        WebSocket  │     socket     │  (WebSocket)
   GET /cache/dat1/… │                   │                │
                     ▼                   ▼                ▼
             ┌──────────────┐    ┌───────────────┐  ┌────────────────┐
             │  io_server   │    │ JS5 source:   │  │ game server    │
             │  HTTP        │    │ torirsserver  │  │ torirsserver / │
             │              │    │ (game port)   │  │ LostCity       │
             │              │    │ or js5_server │  │                │
             └──────┬───────┘    └───────┬───────┘  └────────────────┘
                    └── the cache on disk ┘
```

Who answers what, by kind of read:

| the client asks for | where it comes from |
| --- | --- |
| a dat2 group or reference table (osrs239, osrs230) | IndexedDB, else **JS5** over a WebSocket -- `torirsserver` serves JS5 on its game port (first byte picks), or a standalone `js5_server` |
| a dat1 container or map square (LostCity rs254 / rs289) | IndexedDB, else **io_server's dat1 proxy**, `GET /cache/dat1/…`: a page cannot speak the 2004 on-demand protocol (raw TCP) and the jag archives have no CORS |
| the manifest, RevConfig INIs, plugin scripts | IndexedDB with a validator, revalidated against **io_server** `GET /boot/<path>` |
| the player's own files | IndexedDB only |

The page and the module come from `io_server` too. So a run always has
`io_server` plus a game server, and for a dat2 world the game server is also
the JS5 source. There is one web lane; the "wire" lane, in which the browser
held no cache and every read was a `POST /io` to io_server, was removed (see
the note in `src/platform/platform.mk`). io_server still answers `POST /io`
and `make -C src test-io-wire` still checks the codec, but no client build
sends to it.

---

## The five servers

| server | binary | what it owns | where |
| --- | --- | --- | --- |
| game | `torirsserver` | the world | the game port (43594) |
| account | `account_server` | player accounts -- credentials, flags, saves, display names -- and the lock that says which world has each character (the login server) | `/svc/account`, 127.0.0.1:8091 |
| hiscores | `hiscores_server` | the characters' records: hiscores, experience history, sessions, the adventure log | `/svc/hiscores`, 127.0.0.1:8093 |
| website | `website_server` | the public front door: the sign-in gate and the **user** accounts behind it (web logins, invites, links), OAuth, the account site, staff pages, the player editor | public :8088; `/svc/users` |
| IO | `io_server` | the raw client page and its assets, manifests, the web client's IO, the black box, plugins, the map editor's pipe, and JS5 (`--js5-port`) | behind the website, 127.0.0.1:8089; alone :8088 |

**Each is a handler, so any can run inside another's process** -- a world
hosts the account server when `TORIRS_ACCOUNT_SERVER` names none;
`website_server --host io|hiscores|account` hosts those -- or on its own, over
HTTP. Between processes every request is **signed**: an HMAC-SHA256 of the
method, the path, the time and the body's SHA-256, under the key all five
hold (`TORIRS_SERVICE_KEY`, else `<saves>/service.key`, made on first use),
sent as `X-Torirs-Service` and checked within two minutes
(`src/service/service_auth.h`). An unsigned request to a `/svc/` route is a
401, so the internal servers are as closed on `--bind-all` as on 127.0.0.1;
servers on other machines are given the same key. A call within one process
is direct and needs none (`src/service/service_link.h`,
`src/service/service_host.h`).

Clients find the others with `TORIRS_ACCOUNT_SERVER`, `TORIRS_HISCORES_SERVER`,
`TORIRS_WEBSITE_SERVER` and `TORIRS_IO_SERVER` (`host:port`), defaulting to
127.0.0.1 and the ports above.

### How they talk

```
  browser ──HTTP──▶ website ──signed──▶ io          the page, its assets, the cache
     │                 ├────signed──▶ account       sign-in links, OAuth, the player editor
     │                 └────signed──▶ hiscores      the hiscores and player pages
     │
     └──WebSocket──▶ game ──signed──▶ account       each login takes the character and
                       │                            its save; each logout hands it back
                       └──signed, never waited on──▶ hiscores   stats, sessions, the log

  torirsserver --account …  (an operator's command, not the running world)
                       ──signed──▶ account, website (web logins, invites), hiscores (staff unranked)
```

- **A browser only ever reaches the website and the game.** The website
  answers the gate, the account site and OAuth itself and forwards the rest
  (the client page, its files, `/boot`, the cache, the black box) to the IO
  server, passing `If-None-Match` and keeping the answer's type, `ETag` and
  `Location` (`ServiceLink_Forward`). The IO server behind it
  (`--behind-website`) answers signed requests only.
- **A user account is not a player account.** A web login is the website's
  (`<saves>/website.sqlite`): it opens the site and holds the player accounts
  linked to it. A player account is the account server's (`<saves>/accounts/`):
  it is what you play as.
- **A character's save belongs to one world at a time.** A login takes it from
  the account server, which notes which world has it, under which boot and
  token (`account_leases.journal`). The world holds it in
  `<saves>/worlds/<world>/` and saves there while the player plays; the
  logout hands it back, and only then is the account server's copy written. A
  world that stops hands back every save it holds; one that crashed recovers
  them at its next start. `--account release <name>` frees a character from a
  world that is never coming back.
- **The hiscores are told, never asked.** The game spools what happened
  (`hiscores_spool.tsv`) and sends it in order; a hiscores server that is down
  loses nothing, and the game never waits for it.

### Starting them: one call, `torirsd`

```sh
torirsd torirsd.ini            # start every server; run until stopped
torirsd --check torirsd.ini    # print what would run, in order
```

`torirsd` (`src/daemon/torirsd.c`) starts a deployment's servers from one
file, and they come up and go down together:

- **Up in order.** Each `[server.<name>]`, in the file's order, must answer on
  its `ready` port before the next starts: account and hiscores, then IO, then
  the website, then the game, so nothing starts asking a server that is not
  there yet. If any port already answers before anything starts (another
  torirsd, or a server left from a crashed set), nothing starts.
- **Down in reverse.** SIGTERM or SIGINT stops the game first, so its logouts
  hand the saves back while the account server can still take them, and the
  account server last. A server that does not stop within `stop_timeout_ms`
  is killed.
- **Down together.** When any server exits on its own, the rest are stopped
  the same way and torirsd exits 1, so systemd's `Restart=always` (or
  `supervise.ps1`) restarts the whole set, never one server under the others.

Each server's output goes to `<logs>/<name>.log`. Each runs in its own process
group, so a Ctrl-C reaches torirsd alone; under systemd the unit says
`KillMode=mixed` for the same reason.

```ini
[torirsd]
logs = logs
start_timeout_ms = 180000        ; per server -- the game loads its content
stop_timeout_ms = 90000          ; per server -- the game saves everyone

[env]                            ; set for every server
TORIRSSERVER_SAVES = saves
TORIRS_ACCOUNT_SERVER = 127.0.0.1:8091
TORIRS_HISCORES_SERVER = 127.0.0.1:8093
TORIRS_IO_SERVER = 127.0.0.1:8089
TORIRS_WEBSITE_SERVER = 127.0.0.1:8088

[server.account]
run = bin/account_server
args = --port 8091               ; split at spaces; "double quotes" keep one
ready = 8091                     ; up once 127.0.0.1:<port> answers

[server.hiscores]
run = bin/hiscores_server
args = --port 8093
ready = 8093

[server.io]
run = bin/io_server
args = --behind-website --port 8089 --manifest manifests/manifest_osrs242.ini --root build-web --boot-root .
ready = 8089

[server.website]
run = bin/website_server
args = --port 8088 --gate "/?args=--manifest,manifests/manifest_latest.ini&ws=ws" --io 127.0.0.1:8089
ready = 8088

[server.game]
run = bin/torirsserver
args = 43594 --rev osrs242 --gate
ready = 43594
env = TORIRSSERVER_WORLD=world-1 ; this server only; repeatable
```

An unknown key is an error, not a skipped line. The package writes its own
`torirsd.ini` (`build_package.py`), and its `run.sh`, `run.cmd`,
`supervise.ps1` and the NUC's systemd unit each run just `bin/torirsd
torirsd.ini`. Fewer processes are a shorter file: `website_server --host
io --host hiscores --host account` and a game with no `TORIRS_ACCOUNT_SERVER`
are two servers.

---

## io_server

```sh
./src/build/io_server --manifest manifests/manifest_osrs239.ini    # http://localhost:8088/
./src/build/io_server --root build-web --boot-root . --port 8099
```

| route | method | what it does |
| --- | --- | --- |
| `/` and everything else | GET | static files under `--root` (default `build-web`) |
| `/boot/<path>` | GET | a file the client opens by name, under `--boot-root`, with a validator |
| `/cache/dat1/<table>/<archive>` | GET | one raw dat1 container, proxied off the LostCity server the manifest names |
| `/cache/dat1/batch` | POST | several of those, pipelined on one connection |
| `/stats` | GET | one line: which caches are open, what was served |
| `/status` | GET | the same, as a page |
| `/io` | POST | an `IOWire` batch; kept for `test-io-wire`, unused by the client |

`--boot-root` is separate from `--root` on purpose: one is build output, the
other is the source tree the manifests live in, and a server that conflated
them would serve either the wrong file or the whole repository.

### Caches and worlds are opened on demand

`--manifest` is only a preopen. A dat1 proxy request names the manifest it is
booting -- the same path the page fetched through `/boot/` moments earlier --
and the server opens that world's on-demand connection on first use and keeps
it. One process serves every world at once, and changing the manifest in the
page's URL needs no restart. Cache directories arrive from another process, so
they are treated as input: resolved under `--boot-root`, and rejected if
absolute or escaping it.

### Staleness: conditional GETs

Boot files are the client's *configuration* — the manifest and the RevConfig
INIs it names — and they are edited by hand between runs. A page that trusted
its stored copy would boot yesterday's configuration; a page that re-downloaded
every file every time would work but would make an offline start impossible.
The answer is the one HTTP already has.

Every file response carries a validator:

```
ETag: "1786554865-5590"          mtime and size
Cache-Control: no-cache          store it, but ask every time
Access-Control-Expose-Headers: ETag
```

and a request that presents `If-None-Match` with a matching tag gets `304 Not
Modified` with no body.

Three details that are load-bearing:

- **`no-cache`, not `no-store`.** `no-store` forbids the browser from keeping
  the copy it would revalidate, which defeats the whole mechanism. Responses
  without a validator — a proxied dat1 container, `/stats` — still say
  `no-store`, because those genuinely may not be reused.
- **`Access-Control-Expose-Headers`.** A cross-origin response's `ETag` is
  hidden from script unless it is exposed, and a validator nobody can read is
  the same as no validator.
- **mtime + size is not a content hash** and does not claim to be. A file
  rewritten within the same second at exactly the same length is missed. For a
  manifest someone is editing, that is a rounding error against re-reading it
  on every boot.

The host's side of this is in [WEB_CACHE_INDEXEDDB.md](archive/2026-08/WEB_CACHE_INDEXEDDB.md).

---

## JS5: torirsserver's game port, or js5_server

```sh
./src/build_opt/torirsserver 43594 --rev osrs239          # game + JS5 on one socket
./src/build_opt/js5_server --cache cache.osrs239 --revision 239 --port 43594
```

The osrs239 launch profile has no separate JS5 process: `torirsserver` serves
JS5 on its game port, and the page's default JS5 port is that game port.
`js5_server` is the standalone form of the same service -- a read-only
revision-239 cache service. The protocol is documented in full in
[JS5_SERVER.md](archive/2026-08/JS5_SERVER.md); what matters here is how it fits the browser.

### One port, two framings

The first byte decides, and nothing else does: an HTTP upgrade opens with `'G'`,
a JS5 stream with opcode 15. So a desktop client and a browser reach the same
port, and the session state machine never learns which transport it is on.

The WebSocket branch is not a convenience. Emscripten implements BSD sockets as
WebSockets, so the browser build's `connect()` *is* an upgrade request — a
server that speaks only raw TCP is unreachable from a page, with no bridge in
front of it.

The framing lives in `js5/server/js5_server_conn.[ch]`, which has no socket in
it. That is what lets the same connection type be hosted by a different loop
later without duplicating the handshake.

### Staleness: the cache can change underneath it

Everything the server answers with is a snapshot taken when the cache was
opened — the master index, the CRC and version each archive is validated
against, and the decoded reference tables. Repack the cache while the server
runs and that snapshot describes a file that is no longer there: it would hand
out a master its own dat2 disagrees with, and every group read would fail its
CRC with nothing saying why.

So the reactor re-stamps the cache once a second (two `stat` calls on the dat2
and idx255 — every archive write touches one, every reference-table write the
other) and reloads when they move:

```
js5_server: cache.osrs239 changed on disk — reloaded, master=205 bytes
```

Three properties worth knowing:

- **A failed reload is not fatal.** A repack in progress genuinely looks
  corrupt — the writer is mid-file — so the rebuild goes into a scratch store
  and is swapped in only on success. On failure the previous contents keep
  being served and the next check tries again. Verified by truncating a dat2
  under a running server: it says so once, keeps answering, and reloads cleanly
  when the file is restored.
- **The swap is in place.** A session holds a pointer to the store for its
  lifetime, so the contents are replaced inside the object rather than the
  object being replaced. Blobs already handed to a session are owned copies.
- **Sessions mid-download are not told.** JS5 has no message for "the cache
  moved". A client holding the previous master fails a CRC on its next group,
  drops the connection and re-primes — which is exactly the recovery path a
  corrupt local copy already takes.

### What it does not do

No authentication, no origin check, no encryption, and it exposes every group
in the cache. Accepting WebSockets means a browser can reach it directly, which
makes the loopback default matter more rather than less: any page the browser
loads can open a socket to it. `--bind 0.0.0.0` only where the surrounding host
controls who can reach it.

---

## Running it

```sh
./launch run osrs239-web        # torirsserver + io_server, then the page URL
```

By hand, the same two processes:

```sh
make -C src web                                  # module + both servers
TORIRSSERVER_CACHE=cache.osrs239 ./src/build_opt/torirsserver 43594 --rev osrs239 &
./src/build/io_server --manifest manifests/manifest_osrs239.ini --root build-web --boot-root .
```

```
http://localhost:8088/?args=--manifest,manifests/manifest_osrs239.ini
```

`run-live.sh web <manifest> …` drives the same pair from a script, starting
`io_server` as its own child so a stopped script does not leave a process
holding the port, and a native `ToriRSServer` for a local live world.

## Ports and where the page dials

| | default | changed with |
| --- | --- | --- |
| `io_server` HTTP | 8088 | `--port`; the page derives `/boot`, `/stats`, `/cache/dat1` from its own URL, `?io=` overrides |
| JS5 | `ws://<page host>:43594` | `?js5_host=`, `?js5_port=`, or `?js5_url=` |
| game socket | the manifest's `ws_host:ws_port` | `?ws=` |

Two WebSockets leave the page, JS5 and the game, and both default to a plain
`ws://host:port`. That is right on a LAN and wrong behind anything that
terminates TLS: an `https:` page may not open `ws:` (mixed content, refused
before connecting), and a reverse proxy reaches a server by path, not port.
`?ws=<url-or-path>` names the game socket; JS5 then dials the same URL, since
the server picks JS5 or game off the first byte. `?js5_url=` names JS5
separately if the two ever split.

---

## Deploying it: one zip

```sh
make -C src deploy                  # -> build/deploy/torirs-osrs243-<date>-<sha>.zip
python tools/deploy/build_package.py --skip-build   # restage what is built
```

`tools/deploy/build_package.py` builds the script pack (if stale), the
web client and the five servers with `torirsd`, then stages `bin/`, `build-web/`,
`cache.<world>/`, the slice of `OSRS-Content/osrs-content` torirsserver
opens (not the 11 GB selftest corpus, and only the `.jm2` maps), the manifest
rewritten for that layout, `revconfig/`, `script/`, `torirsd.ini` and start scripts, and zips
it. The servers are native binaries, so run it on the OS that will host the
package. The zip's README covers running it; `install-windows-task.ps1`
registers a startup task and the firewall rules on Windows.

`--server-cache` (opt-in) ships the world on the server cache instead
(docs/PACK_REVCONFIG.md, "Packaging"): after the script pack it takes the
world's committed pack revconfig, `<content>/pack/<world>/`, builds the
server pack as before (still staged, no longer read), and `torirspack build`
writes the client cache and the server cache as one stamped pair straight
into the stage, as `cache.<world>/` and `cache.<world>.server/`.
`torirsd.ini` gains `TORIRSSERVER_SERVER_CACHE`. For osrs243 it builds the
live world's layout, pack/torirs (scripts from `build_torirs` too): this is
the live deploy's command. The client cache is built with no base
(`--exact`), so every group the world does not change is the pristine
`cache.<world>`'s own bytes, and a client holding that cache fetches only the
world's groups (10). `--lane torirslive` is the old spelling of
`--server-cache` (the live host's build script still passes it) and builds
the same package, with a note in the log; any other `--lane` is refused,
since there are no lanes: a world is a pack revconfig. `make -C src torirsserver-servcache` builds the same pair for a
developer into `build/servcache/<world>/`.

Behind a TLS-terminating reverse proxy: `ws=ws` on `https://host/torirs/`
sets the game socket to `wss://host/torirs/ws`, and JS5 follows it; the proxy
pipes that path's upgrade raw to the game port, where the server terminates
the WebSocket itself. Every HTTP default (`/boot`, `/stats`) is relative to the
page's directory, so a prefix mount needs no other configuration. This was
learned the hard way: the first public deployment routed the game socket and
not JS5, and every cache read came back empty.


`--world osrs241` packages the current revision instead (its cache, manifest
and revconfig); the default is still `osrs239`.

---

## The sign-in gate

A world on the internet runs the game and the website with `--gate`, and then
**nothing answers without the gate's cookie**:

```sh
TORIRSSERVER_SAVES=saves torirsserver 43594 --rev osrs242 --gate
TORIRSSERVER_SAVES=saves website_server --port 8088 \
    --gate '/?args=--manifest,manifests/manifest_latest.ini&ws=ws' \
    --host io --manifest manifests/manifest_osrs242.ini --root build-web --boot-root .
```

`--host io` runs the IO server inside the website. Alone, it is
`io_server --behind-website --port 8089 --manifest ...` and the website is
started with `--io 127.0.0.1:8089`: it then forwards every signed-in request
it does not answer itself, signed, and the IO server answers nothing that is
not.

Land on `manifest_latest.ini`, never on a revision's manifest: the package
writes it as a copy of `manifest_<world>.ini`, so the landing, a bookmark and a
phone's home-screen icon (which saves the page's URL) survive the move to the
next revision. The page keys its cache on `[cache:boot] dir`, not the
manifest's name, so the new revision still gets its own cache.

| server | without a good cookie |
| --- | --- |
| website_server, any route | GET: `303 /login`; anything else: `401` |
| torirsserver, WebSocket upgrade (game and JS5) | `403 Forbidden`, closed |
| torirsserver, raw TCP | closed at the first byte (no cookie can ride on it) |

The website serves the gate's own pages, plain HTML with nothing else loaded:
`/login`, `/invite/<code>` and `/logout` (`src/websiteserver/website_gate.c`). Signing
in sets `torirs_gate=<name>.<expiry>.<hmac>` (30 days, `HttpOnly`,
`SameSite=Lax`, `Secure` when `X-Forwarded-Proto: https`) and lands on the
URL given to `--gate`. torirsserver reads the same cookie off the upgrade
request; the two processes share only the key, `<saves>/gate/gate.key`, which
whichever starts first writes.

**Two accounts, unrelated.** The gate's login is a *web login*, kept by the
website (`<saves>/website.sqlite`, `src/websiteserver/website_users_db.h`)
with the invites, and made only from an invite or by the operator:

```sh
TORIRSSERVER_SAVES=saves TORIRSSERVER_GATE_URL=https://torirs.example.com \
    torirsserver --account invite [name]      # prints the link; one use
torirsserver --account revoke <login>         # it cannot sign in again
```

The database's first open imports what the files held before it --
`<saves>/gate/<name>.ini`, `gate/invites/<code>.ini`, every save's stats and
each `history/<name>.log` -- and nothing reads those files again.

Past the page, the game asks for a *player account* (`<saves>/accounts/`) the
usual way: the first login claims a name. Both are held to the same password
rules -- 8 to 20 characters, a letter and a digit, no spaces, not one character
repeated, not containing the name (`ToriRSServer_AuthPasswordProblem`). Five
wrong passwords for one web login lock it for ten minutes.

**Accounts from the shell.** The package ships `torirsctl`, which wraps
`torirsserver --account` with no-echo password prompts (the password reaches
the binary on stdin, never as an argument): `create-admin <name>`,
`create-player <name>`, `admin <name> on|off`, `password <name>`,
`unlink <name>`, `create-login <name>` (a web login without an invite),
`revoke-login <name>`, `invite [name]` and `list`. It runs beside the live servers: every record is
read again at each login.

From anywhere else, `tools/deploy/torirsctl <command>` runs the NUC's copy
over SSH: to `mrobertevers.com` (the cloud proxy), and through it over
WireGuard to the NUC (`--lan` goes straight to its LAN address instead). The
password prompt happens on the NUC through the SSH terminal; piped stdin is
passed through. Hosts and keys default to this deployment's and are
overridable (`TORIRSCTL_PROXY`, `TORIRSCTL_NUC`, ... -- see the script's
header).

**Staff.** `torirsserver --account admin <name> on` sets `admin = 1` on a
player account; the next login is staff level 2 -- the Jagex moderator's gold
crown on public chat and private messages, and permission to cheat. Wherever
passwords are checked, a `::command` (CLIENT_CHEAT) or a world-map click
teleport from anyone else is refused and logged (`ToriRSServer_PlayerMayCheat`).
A development server lets everyone cheat, since a name proves nothing there.

### Player accounts over OAuth: Play Now

Behind the gate, the website also serves OAuth for PLAYER accounts
(`src/torirsserver/torirs_server_oauth.h`, asking the account server), and
every endpoint needs the gate cookie like everything else:

| route | what it does |
| --- | --- |
| `POST /oauth/token` | RFC 6749: `grant_type=password`, `refresh_token` (rotating; a reused one revokes its family) or `authorization_code` (PKCE S256 only). Public client `torirs-client`, scope `gamesso.token.create`. Answers JWT access (10 min) and refresh (30 days) tokens, HS256 under `<saves>/oauth/signing.key`. |
| `GET\|POST /oauth/authorize` | The code flow's player-account sign-in page, then a redirect to a same-origin path or a loopback URI with `?code=&state=`. |
| `POST /oauth/revoke` | RFC 7009. |
| `POST /game/play` | The deob's play call: a Bearer access token (header or `access_token=`) for `{"token": <one-time login>}`, good for 60 s. |
| `GET /.well-known/oauth-authorization-server` | RFC 8414 metadata. |

The game never sees a JWT. As in the deob's launcher login, the client trades
its access token at `/game/play` for a one-time login token and sends THAT in
the login block's RSA section with auth type TOKEN; torirsserver spends it
(`ToriRSServer_OAuthRedeemOtl`). A 1024-bit RSA block has no room for a JWT, and
the deob does not try.

A world whose manifest says `[net:boot] auth=oauth` (package:
`--auth oauth`) opens on the device's saved accounts, one Play Now card each,
laid out by count (`app_title_layout_accounts`); "Log in with another account"
opens the password form, which then signs in with the password grant (a new
name is claimed there, under the password rules), and the account icon in the
form's corner goes back to the cards. The accounts file (`TORIRS_ACCOUNTS`,
default `accounts.ini`) is the client's own and travels as FILE_READ/WRITE, so
on the browser it lives in IndexedDB. The client's requests are SCRIPT items
named `auth/token` and `auth/play` that lend a form body, the launch service's
convention: the browser executor POSTs them to the page's own origin, where the
cookie rides along; the desktop one to `TORIRS_AUTH_URL` with
`TORIRS_GATE_COOKIE` (plain http, so a LAN gate only).

### Player accounts linked to the web login

A web login (the "user account") can take player accounts under it. Behind
the gate a page always has a web login, so on an `auth=oauth` world the title
asks the gate who it is (`POST /account/players`) and puts that login's linked
accounts on Play Now cards ahead of the device's own.

| route | what it does |
| --- | --- |
| `POST /account/players` | `{"user": <web login>, "players": "A\nB"}`: the linked accounts, newline separated |
| `POST /account/link` | `username` + `password` of an existing player account: proves it is the linker's, links it, and answers a one-time login (`{"token","name"}`) so linking also plays. A name with no account is refused; accounts are made by logging in to the game |
| `POST /account/play` | `player`: a one-time login for a linked account, on this session |

Submitting the password form while signed in to the gate opens a prompt:
**Link account** (the call above) or **Log in** (the ordinary password grant,
leaving the account unlinked). A name that is already linked to this login
skips the prompt and plays.

A link mints a random **link token**. The web login's links database,
`<saves>/gate/links.sqlite` (mode 0600; one row per player account), keeps the
token; the player's own record, `<saves>/accounts/<name>.ini`, gains
`managed_by = <web login>` and `link_hash = SHA-256(token)`. `/account/play`
mints a one-time login only when the record names the session's login AND the
stored token hashes to `link_hash`. So:

- **Only an existing account.** A link never creates a player account: a name
  with no record in `<saves>/accounts/` is refused (`There is no player
  account by that name.`). Log in to the game once to make it, then link it --
  or make it already linked with the account site's **Create a player
  account** (below).
- **One owner.** Another login cannot link the account even with its password
  (`That account is already linked to another login.`).
- **One live link.** Linking again, even by the owner, mints a new token; the
  old one is dead. That is also how an owner whose database row was lost gets
  the account back.
- **Nothing else signs it in.** Its password is refused everywhere (game login
  reply 3, the password grant, the authorize page); every refresh token it had
  is revoked at the link; an access token or one-time login minted before the
  link is refused.
- **The record is the authority.** A database row the record no longer agrees
  with is dropped the next time the list is read.

`torirsserver --account unlink <name>` clears `managed_by` and `link_hash`,
which gives the account its own password back. With no gate in front (a LAN or
development world) there is no web login: `/account/players` is never answered
and the form signs in with passwords as before, but a linked account still
refuses its password there.

### Devices: a gate ticket for an app

An app that is not a browser on the gate's page -- the Android app, the
RuneLite client -- gets its ticket from io_server itself, before the ticket
check (`src/websiteserver/website_gate.c`):

| route | what it does |
| --- | --- |
| `POST /device/token` `grant_type=password&name=&password=` | the web login's password, throttled as `/login` is |
| `POST /device/token` `grant_type=refresh_token&refresh_token=` | the last refresh token, rotated (a spent one presented again ends the whole sign-in) |
| `POST /device/authorize` `device=<what the app calls itself>` | the device-code grant (RFC 8628): `{device_code, user_code: "BCDF-GHJK", verification_path_complete: "/device?code=...", expires_in: 600, interval: 5}` |
| `GET /device?code=` | the approval page, behind the ticket check: signed out, the browser goes through `/login?next=/device?code=...` and back (the form keeps `next`, and accepts no other kind) |
| `POST /device/approve` `code=&decision=approve\|deny` | from that page; the cookie is SameSite=Lax |
| `POST /device/token` `grant_type=urn:ietf:params:oauth:grant-type:device_code&device_code=` | `authorization_pending` / `slow_down` / `access_denied` / `expired_token` while it waits, then the password grant's answer |
| `POST /device/revoke` `refresh_token=` | sign out on the device |

Every answer is a ticket good for a day and a refresh token good for 30 days
from its last use. The device-code grant exists so the password is typed only
into the gate's own form in a real browser, where the password filler works,
or not at all when the browser is signed in already. Its pending codes live in
io_server's memory for ten minutes (`IoGate.device_codes`, 32 at once).

The approval page must be opened on the **https** host: the ticket cookie is
`Secure`, and a browser drops it from `http://192.168.1.150:8088`. The app's
own calls may use either address -- the codes are the same process's. The
RuneLite client's ToriRS plugin does exactly that (`./launch run
osrs242-runelite-live`: API over the LAN, page on torirs.mrobertevers.com),
and through the proxy (`osrs242-runelite-public`) it first gets an IaP device
session the same way from auth.mrobertevers.com
(mrobertevers-proxy README, "Device codes").

`make -C src test-website-gate-device` runs the whole exchange through
`WebsiteGate_Handle`.

### The account site

Signed in, the gate lands on its own small website (`src/websiteserver/website_site.c`)
rather than straight in the game. It is server-rendered HTML with the styling
inline, and it loads nothing else: no script, no image, no font. The game is
still the landing URL given to `--gate` (`/?args=...`), which every page's
**Play** button opens.

| page | what it shows |
| --- | --- |
| `/` | Play Now, this login's linked accounts, the top five players |
| `/hiscores[?skill=N&page=P]` | everyone ranked overall (total level, then XP) or by one skill, 50 to a page, with a player search |
| `/players/<name>` | combat and total level, total XP, quest points, overall rank, last played, every skill's level, XP and rank, and the adventure log (quests completed). For an account linked to the viewer, also total XP over time (SVG), XP gained over the last day, week and month, and the recent sessions with their length, XP gained and most-trained skill |
| `/account` | the linked accounts (Stats, Unlink); **Create a player account** (a name only; staff also get an Admin box), made and linked to this login in one step; and a form to link an existing one with its name and password, under the same rules as the game's Link account |
| `/admin/users` | staff only: every web login with its linked player accounts (admins marked), **Sign in as** for each, and Create a player account for any login, admin or not |
| `/admin/players/<name>` | staff only: the player editor -- skills, backpack and equipment, bank, other containers and varps, with the game's own icons; online players edited live through the game, offline ones in their save (below) |
| `/admin/players[?q=K]` | staff only: every player account (`<saves>/accounts/`) with the login it is linked to; per row a login to **Link** it to (or **Move** it to, from another login) with no player password, and **Unlink** |
| `/admin/recordings[?account=K]` | staff only: every recorded session (account, start, length, size, Watch, .bin) and every player account's recording switch |
| `/admin/reports[?kind=bug\|abuse&page=P]` | staff only: the bug and abuse reports players sent, newest first, 50 to a page, with what the reported player said aloud before it (below) |
| `/admin/replay?f=<account>/<file>[&speed=1\|1.5\|2\|4\|u]` | staff only: the game page in replay mode (`/?replay=...` on `manifests/manifest_replay.ini`, JS5 over the game socket), with play/pause, a speed (1x, 1.5x, 2x, 4x of the recording's own pace, or Unlocked), and a tick scrubber over its `ToriRS_Replay` controls |
| `/admin/tests` | staff only: every quest test the package carries; **Run** plays one on this machine (`torirsserver --scriptrun --record`, a throwaway character from the test's fixture, in a world of its own), then its steps with PASS/FAIL and **Watch** in the replay page (below) |

**Creating** (`POST /account/create`, `/admin/users/create`;
`WebsiteGate_CreatePlayer`) writes the same record `torirsserver --account create`
does, under the same name and password rules, then links it to the login at
once (record `managed_by` + `link_hash`, the token in `links.sqlite`). It
refuses a name that has a record, a name with a character save but no record
(a pre-password character a first login would claim), and a login already
holding 16 linked accounts. Nobody types a password: a linked account never
signs in with one, so the record gets 20 random hex digits nobody sees. An
account made this way and later unlinked needs `torirsctl password <name>`
before it can play. Only staff may tick Admin (a forged `admin=1` from
anyone else is a 403); an admin account is taken off the hiscores at creation.

Staff pages sit under one **Admin** tab with their own row: Users, Players,
Recordings. **Players** (`POST /admin/players/link`, `/admin/players/unlink`;
`WebsiteGate_AssignPlayer`, `ToriRSServer_AuthAssign`) links an existing account
the way `/account/link` does -- new token, `managed_by`, links row, refresh
tokens revoked -- but without its password, and from whatever login holds it
now: the old owner's token is dead and its links row is replaced (the table is
keyed by player). The Play Now card keeps the spelling the account was last
linked under.

**The player editor** (`/admin/players/<name>`, `src/websiteserver/website_site_editor.c`;
the page script `src/ioserver/site/player_editor.{js,css}`) shows one player
account as the game does -- the skills tab, the 28-slot backpack, the worn
items on the equipment layout, the bank, every other `[container.<inv>]`, the
varps by name -- and edits it field by field (`POST .../set`, one `k`/`v` per
edit). Where the account is, and how an edit lands, depends on whether the
player is logged in, which io_server asks the game's control link
(`src/websiteserver/website_ctl.c`, docs/archive/2026-10/MAPED_IMPLEMENTATION.md section 4; port
`TORIRS_GAME_PORT`, default 43594):

- **Offline**: the save `<saves>/<name>.ini` is the account. It is edited with
  the map editor's line-preserving codec (`torirsmaped/torirs_maped_acctsave.c`):
  the one line changes, every other line comes back byte for byte, written
  atomically. Anything can be changed: levels or exact experience, any slot of
  any container (an item's vars go with it), varps (0 removes the line), where
  they log in.
- **Online**: the save is stale and the next logout overwrites it, so the page
  shows the game's live state (`CTL_SNAPSHOT`), and an edit is a cheat run as
  the player (`CTL_CHEAT`): a level (`::setlevel`), a varp by name
  (`::setvar`), an item into the backpack (`::item`, then `::wield` for an
  equipment slot), the backpack emptied (`::clearinv`). Everything else is
  greyed out with why, and **Log out** (`POST .../logout`, `CTL_LOGOUT`) logs
  the player out, waits until the game has written their save, and the page is
  then the offline editor.

The art -- every obj's inventory icon in 36x32 atlas sheets (rendered by the
client's own ToriDraw obj-icon raster, bank notes and stack piles included),
the skill and equipment-slot icons, and the item, varp and inv names -- is
`build-web/admin-art/`, made per cache by `tools/entity_viewer/ev_icons`
(about 4 s, ~10 MB); the deploy package runs it. Without it the editor works
with ids for names. Each edit and logout is logged by io_server.

**Sign in as** (`POST /admin/users/sign-in-as`) re-issues the gate cookie for
the chosen login (12 hours) and keeps the staff login's own ticket in a second
cookie, `torirs_gate_staff`. The browser then IS that login: its `/account`,
and in the game its Play Now cards (`/account/players`, `/account/play`), so
staff play its linked accounts with no client change. Staff pages are closed
while signed in as a non-staff login; a bar on every page offers **Return to
<staff>** (`POST /account/return`), which restores the staff ticket from the
second cookie, and Sign out clears both. io_server logs each sign-in-as,
return and creation.

### Players' reports

The chatbox's **Report** button sends BUG_REPORT ("Report game bug") or
SEND_SNAPSHOT ("Report abuse"). The world keeps each as one file,
`<saves>/reports/<account>/<yyyymmdd-hhmmss>-bug.ini` or `-abuse.ini` (UTC),
under the account that sent it (`src/torirsserver/torirs_server_reportfile.h`),
and `/admin/reports` shows them to staff; there is no other way to read them.
An abuse report carries the last lines (ten at most, of the ten minutes before)
that the reported player said aloud: the world remembers those in memory only.
A mute that staff ask for is noted; the game has none to give. One account may
send 10 bug and 30 abuse reports a day, with a pause of 60 and 15 seconds
between two (`k_report_limits`, torirs_server_report.c). The world deletes a
report after `TORIRSSERVER_REPORT_KEEP_DAYS` (90).

### Session recordings

An account whose record says `record = 1` has every packet of every session
written down, both directions, as an RSProx recording
(`src/torirsserver/torirs_server_recording.h`):
`<saves>/recordings/<account>/<yyyymmdd-hhmmss>.bin`, one file per login, a
reconnect continuing the same file as RSProx's RECONNECT frame. The login block
(password or token) is never written. Switch it with
`./torirsctl record <name> on|off` or the buttons on `/admin/recordings`; it is
read at each login. Staff is a web login with a linked player account that has
`admin = 1`; nobody else gets the pages or the files. An idle player is about
20 KB a minute. The files are the same format the rsprox tools and
rsprox-index read, and the native client plays one with
`--manifest manifests/manifest_osrs242_replay.ini --replay <file>`
(`--replay-speed 2` for twice its pace).

### Watching a quest test

The browser's client cannot play a quest test: the driver needs the
in-process world, which the web build does not link. `/admin/tests`
(`src/websiteserver/website_site_tests.c`) plays it on the server instead: one
`bin/torirsserver --scriptrun script/tests/quests/<id>.lua --record ...` at a
time, at nice 10, with the world's cache and content but none of the live
services (account and hiscores servers, the gate, the saves) and
`TORIRSSERVER_DEV=1` for the tests' setup cheats. The character is new each
run, made from the test's fixture under `<saves>/test_runs/<id>/` (its
`out.log` and `ledger.tsv` beside it, replaced by the next run of that test).
The recording is the bot's side of the session, stamped 600 ms a tick
whatever the runner's own pace (`ToriRSServer_RecordingClockSet`), at
`<saves>/recordings/test_<id>/<yyyymmdd-hhmmss>.bin`, so the Recordings page
lists it too. A run takes seconds; the page polls `/admin/tests/status` and,
with "Watch when it finishes", opens the replay at the chosen speed. Not in
it: the bot's own inputs (the replay shows what the server sent), and
anything after a test logs out (`t.relog` ends the recording). The package
carries `test/quests/*.lua`, its fixtures and the scripts manifest
`script/tests/tests.ini` (`stage_quest_tests`).

### The hiscores server

```sh
TORIRSSERVER_SAVES=saves ./src/build_opt/hiscores_server [--port 8093]   # make -C src hiscores-server
```

One process owns `<saves>/hiscores.sqlite` (`src/hiscoresserver/`): the
hiscores, experience history, sessions and the adventure log. Its first open
copies its rows out of `<saves>/accounts.sqlite`, the database it was split
from (the web logins in it went to the website's `website.sqlite`), or with
none, out of the saves and history files before it. Its routes are
`/svc/hiscores`, signed:

- **The game server sends and never waits.** A world that checks passwords
  queues a record when a login finishes, once a minute per player when the
  stats moved (compared, not hooked, so every writer of experience is seen), at
  the logout save, and for each `adventure_log` line content writes (a
  completed quest, from `~quest_complete_rewards_at`). The socket host appends
  them to `<saves>/hiscores_spool.tsv` once a tick (buffered, never synced) and
  sends them, signed, from its select loop on a non-blocking socket
  (`torirs_server_hiscoreslink.h`). The hiscores server applies each record
  once by its sequence number and acknowledges it; the spool keeps whatever is
  not acknowledged, across restarts of either side, so a hiscores server that
  is down costs the world nothing and loses nothing. The game server links no
  sqlite.
- **The website asks** (`hiscores_client.h`): one request per site page -- a
  player page is a single view with the ranks, the gains, the chart, the
  sessions and the log. When the hiscores server does not answer, the site says
  so (503), never "no such player".
- **`torirsserver --account admin`** tells it at once: staff are not ranked.

`TORIRS_WORLD_NAME` names a world's records (default `world`). It is not
the lease name (`TORIRSSERVER_WORLD`), and it must not change under a world
with history: the hiscores server drops records it has seen by the source's
last number, and a world resends its spool at every start, so a renamed
source has every spooled record applied a second time.

A session dropped before its scene loaded records nothing. The site's reads
are prepared queries -- a page of the hiscores is a range of one index, a rank
a count along it -- and nothing lists the saves.

Staff (`admin = 1` in the account record) are not ranked: they appear on no
hiscore list and push nobody down, and their adventure log shows only on their
own page. The flag is read at every login, and `--account admin` and `--account
create ... admin` apply it at once. Experience over time is kept per day: a
stat's row for each day it changed, so a gain over a day, a week or a month is
one lookup per skill. Session history is private to the login its account is
linked to.

### The account server (the login server)

```sh
TORIRSSERVER_SAVES=saves ./src/build_opt/account_server [--port 8091]   # make -C src account-server
```

A **user account** is a web login, the website's: a bucket that player
accounts are linked into, nothing a world logs in with. A **player account**
is a character: its credential (`<saves>/accounts/<name>.ini` -- password,
admin and record flags, the web login it is linked to), its save
(`<saves>/<name>.ini`) and its display name (`<saves>/names/`). The account
server (`src/accountserver/account_server.h`) is the one owner of all three:
every world's login and logout, the website's gate, site and player editor,
the OAuth grants and `torirsserver --account` ask it (`account_client.h`).

**Who has the save.** A world's login takes the character and is handed the
server's copy of its save -- or is refused with Jagex's response 5 ("Your
account is already logged in") when another world has it. While the
character plays, its save is the world's: kept in the world's own directory,
`<saves>/worlds/<world>/<name>.ini` beside a `<name>.lease` file, and written
there at every save. The server is not touched again until the logout, when
the world hands the save back under the lease's token; the server writes it
and clears its note of which world had the character. The note does not
lapse:

- **A world that crashes** still has the saves on its disk. Its characters
  cannot log in anywhere else (the copy on the server is older) until it
  starts again, finds them, and hands them back; its start (`/hello`) names
  them, and lets go of anything else it held.
- **A world that is not coming back:** `torirsserver --account release <name>`
  takes the character back. It logs in from the server's copy, and if that
  world ever returns, its own copy is refused (set aside under
  `<saves>/worlds/<world>/refused/`), never written over the newer one.
- **A return the server does not answer** stays on the world's disk and is
  offered again every 15 s; the character stays the world's meanwhile.

Leases survive a restart of the server (`<saves>/account_leases.journal`),
and the saves directory is locked while one runs (`<saves>/account_server.lock`).
An unanswered check refuses the login with response 8 ("Login server offline").

Where it runs:

- **One world:** nothing to start. A world that checks passwords and names no
  server hosts one itself, serving `/svc/account` on 127.0.0.1:8091 from a
  thread for the website and `--account` beside it.
- **Several worlds on one saves directory:** run `account_server`, and start
  every world with `TORIRS_ACCOUNT_SERVER=127.0.0.1:8091` and its own
  `TORIRSSERVER_WORLD` (the default is `<host>:<port>`). A world that names no
  server finds the directory locked and refuses to start rather than keep a
  table of its own.

`TORIRS_ACCOUNT_SERVER=host:port` points the website and `--account` too. A
development world (`--dev`) takes no leases, checks no passwords, and keeps
its saves in `<saves>/` as before.
