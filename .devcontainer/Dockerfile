# Build-only toolchain for the bridge. This container compiles bridge/out/* — it does
# NOT run the app: the Bottles/Wine/USB steps stay on your host (scripts/setup.sh,
# scripts/run.sh). After building here, run `scripts/setup.sh --skip-build` on the host.
FROM debian:bookworm-slim

#  gcc + pkg-config + libusb-1.0-0-dev  → the Linux daemon (djibridged)
#  gcc-mingw-w64-i686                   → the 32-bit Windows shim (libusb0_dji.dll) + shimtest.exe
#  unzip                                → scripts/setup.sh can open a zipped installer
# libc6-dev is only a *Recommends* of gcc on Debian, so with --no-install-recommends it
# must be named explicitly (otherwise <arpa/inet.h> etc. are missing).
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      gcc libc6-dev pkg-config libusb-1.0-0-dev gcc-mingw-w64-i686 unzip make ca-certificates \
 && rm -rf /var/lib/apt/lists/*

# A non-root user whose UID matches the common single-user host (1000), so files the
# build writes into the mounted workspace are owned by you. If your UID differs, either
# rebuild with --build-arg USER_UID=$(id -u) USER_GID=$(id -g), or run the container with
# --user "$(id -u):$(id -g)".
ARG USERNAME=builder USER_UID=1000 USER_GID=1000
RUN groupadd -g "$USER_GID" "$USERNAME" \
 && useradd -m -u "$USER_UID" -g "$USER_GID" -s /bin/bash "$USERNAME"
USER $USERNAME
WORKDIR /workspace
