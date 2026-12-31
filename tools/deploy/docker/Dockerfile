# The world's execution environment -- and nothing else.
#
# This image deliberately contains NO game binary, NO cache, NO content and NO
# web client. The deployment is the package tools/deploy/build_package.py
# stages (torirs-<world>/, built for Linux by build-package.sh), bind-mounted
# in at run time (compose.yaml), so shipping a new build is a sync and a
# `docker compose restart`, never an image rebuild. What the image owns is the
# part that genuinely belongs to the container: a pinned userland for the
# package's binaries to run against, an unprivileged user to run them as, and
# the entrypoint that checks the mounts and runs the package's own supervisor,
# `bin/torirsd torirsd.ini`, as the live host's systemd unit does.
#
# Pinned to bookworm on purpose. The package is built by Dockerfile.builder,
# which is pinned to the same release, so the glibc its binaries link against
# is the glibc they find here. Moving one without the other is how a deploy
# dies with "GLIBC_2.38 not found" on a box that has never been touched.
FROM debian:bookworm-slim

# UID/GID of the user the servers run as. It must own (or be able to write)
# the bind-mounted saves/ and logs/: a container running as any other uid
# cannot write them, and the failure looks like a player whose progress
# silently never persists. Override both to match `id -u`/`id -g` of the
# directories' owner if it is not 1000.
ARG TORIRS_UID=1000
ARG TORIRS_GID=1000

# ca-certificates is NOT installed: nothing in here dials out. procps is here
# only so `docker top`/`ps` inside the container are useful when something is
# wrong at 2am, and it is a few hundred kB.
RUN apt-get update \
 && apt-get install -y --no-install-recommends procps \
 && rm -rf /var/lib/apt/lists/* \
 && groupadd --gid "${TORIRS_GID}" torirs 2>/dev/null || true \
 && useradd --uid "${TORIRS_UID}" --gid "${TORIRS_GID}" \
      --home-dir /opt/torirs --no-create-home --shell /usr/sbin/nologin torirs \
      2>/dev/null || true

COPY entrypoint.sh /usr/local/bin/torirs-entrypoint
RUN chmod 0755 /usr/local/bin/torirs-entrypoint

# The package root. compose.yaml mounts the real one over the top; the
# directory exists here so the mount has somewhere to land and so that running
# the image with nothing mounted fails with the entrypoint's own diagnostic
# rather than a bare "no such file or directory".
RUN mkdir -p /opt/torirs && chown "${TORIRS_UID}:${TORIRS_GID}" /opt/torirs
WORKDIR /opt/torirs

USER ${TORIRS_UID}:${TORIRS_GID}

# Documentation only -- publishing is compose's job. The game (its WebSocket)
# and the website, the package's two public ports (torirsd.ini); the account,
# hiscores and io servers listen on 127.0.0.1 inside the container only.
EXPOSE 43594 8088

ENTRYPOINT ["/usr/local/bin/torirs-entrypoint"]
