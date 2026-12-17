# The world in a container

The container runs **the deploy package the live host runs**, and nothing
else. The live host (the NUC, see `.claude/skills/deploy-torirs/SKILL.md`)
builds its world with

    python3 tools/deploy/build_package.py --server-cache

and runs the staged `torirs-<world>/` with `bin/torirsd torirsd.ini`. Here the
same command builds the same package, for Linux, inside a builder image
(`build-package.sh`), and the container runs the same `bin/torirsd
torirsd.ini` (`entrypoint.sh`). The world, its revision and its layout are the
package's: `build_package.py` names the current revision's world by default
(the cache `cache.<world>/`, the manifest `manifests/manifest_<world>.ini`)
and `--server-cache` builds the live layout, `pack/torirs`, into the stamped
client/server cache pair the world boots from (docs/PACK_REVCONFIG.md, "The
live world is its own pack revconfig", the live build command). The one place this directory names the world is
`TORIRS_WORLD` in `.env.example`: build_package.py's default, the current
revision, so `build-package.sh` passing `--world` builds what the live host
builds without it.

The image holds no binary, no cache, no content and no web client; the
package is bind-mounted in read-only. Shipping a new build is
`build-package.sh`, `sync-payload.sh`, `docker compose restart`; the image is
rebuilt only when the *runtime* itself changes, which is almost never.

What differs from the live host, on purpose:

- **No Android game pack.** The live build script also passes `--android`,
  which needs the NDK and the game pack's signing key, both only on the NUC;
  the builder image has neither, so the container's site serves no
  `/android/`.
- **No deploy button.** The live package names `tools/deploy/autodeploy.sh`
  with `--deploy-cmd`; that script deploys the NUC's own checkout, so a
  container's website says deploys are not set up.
- **Host-specific arguments are yours**: `--ws-host`, `--gate`, `--auth` in
  `TORIRS_PACKAGE_ARGS`.

## The servers

`torirsd` starts the package's five servers in `torirsd.ini`'s order, each
answering on its port before the next, and stops them in the reverse order
(the package README, "The servers"):

| server | listens (inside the container) |
|---|---|
| account | 127.0.0.1:8091 |
| hiscores | 127.0.0.1:8093 |
| game (`torirsserver`) | 0.0.0.0:43594, published |
| io | 127.0.0.1:8089 |
| website | 0.0.0.0:8088, published |

Before any server, every start runs `bin/torirsserver --migrate-saves saves`
(`[before.migrate_saves]`), which stops at once once `saves/save-format.txt`
says it is done.

When any server exits on its own torirsd stops the rest and exits 1, and
`restart: unless-stopped` starts the set again, as the live unit's
`Restart=always` does.

## Where things live

All on the Linux host's own disk (`.env`):

| what | `.env` | who writes it |
|---|---|---|
| the world (`torirs-<world>/`, `cache.<world>/`) | `TORIRS_WORLD` | you: build_package.py's default, the current revision |
| the checkout it is built from | `TORIRS_REPO` | you (`git pull`, `git submodule update`) |
| the staged package | `TORIRS_STAGE` | build-package.sh |
| the deployment the container runs | `TORIRS_DEPLOY_ROOT` | sync-payload.sh; mounted read-only |
| everything that persists | `TORIRS_SAVES_DIR` | the servers |
| logs | `TORIRS_LOGS_DIR` | torirsd (`torirsd.log`) and each server (`<name>.log`) |

`saves/` is everything: characters (`saves/<name>.ini`, and
`saves/worlds/<world>/` while one plays), player accounts
(`saves/accounts/`), the website's web logins (`saves/website.sqlite`), the
hiscores (`saves/hiscores.sqlite`), and `saves/service.key`, which signs every
request between the servers. Back it up; a rebuilt image, `docker compose
down` or `docker system prune` cannot touch it.

**Not /mnt/c.** On the Windows box `/mnt/c` is a 9p mount. The world's boot
reads a great many small files: measured there, same binaries, same content,
a payload on `/mnt/c` had not finished booting after 8 minutes; on ext4 the
whole set is up about 3 seconds after the start. And `saves/` holds two
SQLite databases, which want a local filesystem's locking. Back the saves up
to the Windows disk instead, by copying the directory with the world stopped.

Plugin settings (`plugin_prefs.ini`, `plugin_assets/`) and client device
settings (`preferences.ini`) are **device-local and never reach the server**:
`io_server` refuses `TORIRS_IOK_FILE_READ`/`_WRITE` by kind. Making them follow
an account is a server feature, not a deployment change.

## Stopping is safe

The game writes a character's save when that character logs out. `docker
stop` sends SIGTERM to torirsd (through compose's `init: true`), which stops
the servers in the reverse of their start: the game first, whose logouts hand
every save back to the account server while that is still up. Each server
gets `stop_timeout_ms` (90 s, `torirsd.ini`) before it is killed, and
`stop_grace_period: 120s` keeps Docker's SIGKILL behind that for the game.

So `docker compose down|stop|restart` are safe. `docker kill` is not.

## One-time setup

### 1. Docker Engine on the host

On the Windows box, inside the WSL distro:

    wsl -d Ubuntu -u root -- bash /mnt/c/<path>/install-docker-wsl.sh

Ubuntu's own `docker.io` + `docker-compose-v2`, not Docker's apt repo (it has
no suite for 26.04) and not Docker Desktop (a server wants a daemon). systemd
is PID 1 in the distro, so `systemctl enable` brings the daemon back whenever
the distro starts. The scripts here run `docker` as whoever runs them: that
user needs to be in the `docker` group (`usermod -aG docker <user>`, then a
new login), or run them as root.

Also, on the Windows box: copy `wslconfig.torirs` to
`C:\Users\<you>\.wslconfig` and `wsl --shutdown`. It sets `vmIdleTimeout=-1`
and deliberately does **not** set `networkingMode=mirrored`: mirrored mode
came up, but inbound connections from the LAN to the WireGuard adapter
(10.0.0.5) were refused with every firewall allow in place. The world is
reached through NAT plus `netsh interface portproxy` (step 5).

### 2. The checkout

A plain clone of its own on the host's disk, like the live host's:

    git clone <origin> /var/lib/torirs/src
    cd /var/lib/torirs/src && git checkout v3 && git submodule update --init OSRS-Content
    cp -r <a copy of cache.<world>/> .      # the revision's cache; git does not carry it

Not a worktree or a `--shared` clone (their `.git` points outside the one
directory the builder mounts) and not a Windows checkout under `/mnt/c` (its
`src/build*` hold MinGW objects, and 9p). `build-package.sh` refuses those.

### 3. Configure

    cp .env.example .env      # then edit

`TORIRS_GAME_PORT` / `TORIRS_WEB_PORT` are the **published** ports only. Setting
a host port as the container's port is the obvious mistake and it is silent:
the mapping then points at a port nothing listens on while the log says the
world is up, and only the healthcheck notices.

### 4. Build, sync, up

    ./build-package.sh        # build_package.py --server-cache in the builder image
    ./sync-payload.sh         # the stage -> TORIRS_DEPLOY_ROOT (saves/ and logs/ kept)
    docker compose up -d --build

`build-package.sh` builds the builder image (Debian bookworm, gcc, python3,
git and emscripten 3.1.64, the release `scripts/windows_emscripten_toolchain.ps1`
pins) and runs `build_package.py --server-cache --world $TORIRS_WORLD --no-zip`
in it as your uid,
with `TORIRS_PACKAGE_ARGS` added. The build writes the checkout's objects
(`src/build*`, `build/`) as the live host's does; emscripten's cache is
`build/emcache`. Then it checks that `torirs-<world>/` was staged and that its
`bin/torirsd` is ELF.

The runtime image is pinned to the same Debian release as the builder, so the
package's binaries find the glibc they were linked against.

Accounts, from the host, while the world runs:

    docker compose exec torirs ./torirsctl create-admin <name>
    docker compose exec torirs ./torirsctl list

### 5. Forwarded and kept up (the Windows box)

    .\start-torirs.ps1                 # elevated
    .\install-wsl-keepalive.ps1        # elevated, once: start-torirs.ps1 at boot

`start-torirs.ps1` starts the distro, waits for the ports to answer inside it,
points Windows at them with `netsh interface portproxy`, opens the Windows
firewall to `10.0.0.0/24`, and then holds a WSL session open forever.
`install-wsl-keepalive.ps1` registers it as a startup task running as the
interactive user (WSL distros are per-user; SYSTEM has none).

## The thing that will bite you

**WSL stops a distro when nothing is attached to it, and that stops dockerd,
which stops the container.** It stops it *cleanly* -- SIGTERM, everyone logged
out and saved, exit code 0 -- so there is no crash and nothing in any log
except the world no longer being there. `vmIdleTimeout=-1` stops the idle
timer; the held session in `start-torirs.ps1` stops the "no sessions left"
teardown. Both are needed. If `wsl -l -v` reads `Stopped` while the world is
supposed to be up, this is why.

## Updating without rebuilding the image

    cd $TORIRS_REPO && git pull && git submodule update OSRS-Content
    ./build-package.sh && ./sync-payload.sh && docker compose restart

## Sandboxing

All capabilities dropped, read-only root filesystem (`/tmp` a 64 MB tmpfs),
`no-new-privileges`, non-root user, 512-pid cap, 4 GB / 8 CPU limits, only the
two public ports published. No server needs privilege: they bind ports above
1024, read files and talk TCP. The package is mounted read-only except
`cache.<world>/`, the client cache, which has to be writable because
io_server opens `main_file_cache.dat2` `"rb+"` (`RSCache_Dat2DiskNewFromDirectory`):
on a read-only cache it exits with "no dat2 cache" and torirsd stops the whole
set (the entrypoint checks for this first and says so). Nothing writes it. A
read-only open exists (`RSCache_Dat2DiskNewReadOnlyFromDirectory`; the game
server already boots through it), and moving io_server onto it would let that
mount go. Every other server runs against the read-only package, the server
cache included; only `saves/` and `logs/` are written.

## Troubleshooting

- **`exec format error`**, or the entrypoint says `bin/torirsd is not a Linux
  binary` -- the package was built on Windows. Build it with
  `build-package.sh`.
- **`GLIBC_2.xx not found`** -- `Dockerfile` and `Dockerfile.builder` have
  drifted to different Debian releases. They are pinned to the same one on
  purpose.
- **Container exits immediately** -- the entrypoint checks every mount and
  `torirsd --check torirsd.ini`, and says which failed (`docker logs torirs`).
- **`create mountpoint ...: read-only file system`** -- the deployment has no
  `saves/` or `logs/` directory for the bind mounts to land on.
  `sync-payload.sh` creates both; re-run it.
- **A server will not start** -- torirsd names it and its log:
  `logs/<name>.log` under `TORIRS_LOGS_DIR`.
- **Port unreachable from 10.0.0.1** -- re-run `start-torirs.ps1`. WSL's
  address changes every boot and a stale portproxy rule points at the old one.
  The Windows firewall *drops* rather than refuses, so this presents as a hang.
