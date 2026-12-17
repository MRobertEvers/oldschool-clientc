# The toolchain that builds the deploy package for Linux.
#
# Separate from the runtime image, and never deployed. It runs the live host's
# own build command, `tools/deploy/build_package.py --server-cache`
# (build-package.sh), so the host needs nothing installed -- no gcc, no make,
# no python, no emsdk -- and the package's binaries are built against a pinned
# userland instead of whatever the distro has drifted to.
#
# MUST stay on the same Debian release as Dockerfile. The binaries this image
# produces are dynamically linked against its glibc and run against the runtime
# image's; bumping one alone is how a deploy dies with a GLIBC version error.
FROM debian:bookworm

# build-essential for cc/make (the five servers, torirsd, torirspack, the
# script compiler and ev_icons); python3 for build_package.py and the tools it
# runs; git because it stamps VERSION.txt from the repo; xz-utils, bzip2 and
# ca-certificates for emsdk's downloads.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential python3 git ca-certificates xz-utils bzip2 \
 && rm -rf /var/lib/apt/lists/*

# The browser client (`make web`, build-web/): the emscripten release the
# repository pins for Windows too (scripts/windows_emscripten_toolchain.ps1).
# EM_CACHE is set per run by build-package.sh to a directory in the mounted
# repo, because the build runs as the caller's uid and the ports it fetches
# (SDL2) land in the cache.
ARG EMSDK_VERSION=3.1.64
RUN git clone --depth 1 https://github.com/emscripten-core/emsdk.git /opt/emsdk \
 && /opt/emsdk/emsdk install "${EMSDK_VERSION}" \
 && /opt/emsdk/emsdk activate "${EMSDK_VERSION}" \
 && chmod -R a+rX /opt/emsdk
ENV EMSDK=/opt/emsdk \
    EM_CONFIG=/opt/emsdk/.emscripten \
    PATH=/opt/emsdk:/opt/emsdk/upstream/emscripten:${PATH}

# The repo is bind-mounted at run time rather than copied in: it is tens of
# gigabytes with the cache and the content tree, and copying it into a layer
# would make every build a full transfer of it.
WORKDIR /repo

# git refuses to operate in a tree owned by another uid, which is every
# bind-mounted repo. The build only reads the shas for VERSION.txt.
RUN git config --system --add safe.directory '*'

CMD ["bash"]
