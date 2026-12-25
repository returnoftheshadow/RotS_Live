# Building & running RotS locally (Linux via Docker)

On a Linux machine with 32-bit build support you can build natively instead; see the README.

These steps are for developing and testing. The live game is hosted on Linux.

RotS compiles **32-bit** (`-m32` in `src/Makefile`). That cannot build or run natively
on Apple Silicon / modern macOS (Apple removed 32-bit support in 2019). We build and run
it **unchanged** inside an amd64 Ubuntu 22.04 container, the game server's Linux and
compiler (g++ 11.4), where the game is still built 32-bit. On arm64 Macs, Docker emulates
the amd64 image (with Rosetta when Docker Desktop enables it) and runs the 32-bit game and
tests under QEMU — slower than native, but fine for development.

This keeps the original binary save-file format intact (no code changes), so a Docker
build matches how the live game behaves.

> **Offline data tool (`rotstool`):** `rotstool` has no 32-bit or legacy server dependencies and
> builds natively in 64-bit on macOS without Docker. See [docs/rotstool.md](rotstool.md) for the
> standalone CMake build and test commands.

## Prerequisites

1. **Docker Desktop for Mac** (Apple Silicon build) — https://www.docker.com/products/docker-desktop/
   Verify with `docker --version`. Make sure Docker Desktop is running before the commands below.
2. **World files** at `lib/world/` — required to **boot** (not to compile). These are *not*
   in this repo; `lib/world/` is git-ignored and the upstream `Noobinabox/RotS-WorldFiles`
   repo is no longer publicly available. You need to obtain the world data and place it so
   that files exist at `lib/world/wld*`, `lib/world/mob*`, `lib/world/obj*`,
   `lib/world/zon*`, `lib/world/shp*`, etc. (The game `chdir`s into `lib/` at startup —
   `src/main.cpp` / `config.cpp:58 DFLT_DIR="lib"` — and reads the `world/...` prefixes from
   `src/db.h`.)

## Commands

A helper script wraps the common flows (`scripts/rots-docker.sh`):

```bash
scripts/rots-docker.sh build      # build the toolchain image (first time / Dockerfile changes)
scripts/rots-docker.sh compile    # make setup + make all  -> bin/ageland  (no world files needed)
scripts/rots-docker.sh test       # build and run the unit tests (no world files needed); takes GoogleTest flags
scripts/rots-docker.sh boot       # compile then start the server on port 1024 (needs world files)
scripts/rots-docker.sh shell      # interactive shell inside the container
```

Or directly with compose:

```bash
docker compose build
docker compose run --rm --service-ports rots bash
#   inside the container:
cd /rots/src && make setup && make all      # build
cd /rots && ./bin/ageland                   # run on port 1024 (see "Port and proxy options" below)
```

## Connecting

The server listens on **port 1024** (default `DFLT_PORT`). Published to the host by
compose, so from a second macOS terminal:

```bash
telnet localhost 1024
```

The first character you create is auto-promoted to a level-100 Implementor.

### Port and proxy options

- `-p <port>` sets the port, such as `./bin/ageland -p 4000`. Without it the server uses 1024.
  `make run` uses 3791, or the port in `make run PORT=<n>`.
- `-x` tells the server to **expect a proxy**. It then reads a 4-byte client-IP header from
  each new connection before anything else, which the Rust `proxy/` (WebSocket bridge) sends.
  Plain `telnet` does not send it, so leave `-x` out unless the proxy is in front of the game.

## Notes

- Build artifacts (`bin/ageland`, `*.o`) land on the host via the bind mount, but the
  binary is a 32-bit Linux (i386) ELF — it only runs inside the container.
- On an Apple Silicon Mac, two unit tests fail under emulation:
  `RotsNetQuality.AConnectionToThisMachineIsReadAndMarked` and
  `RotsNetQuality.AnyLoopbackAddressIsThisMachine`. They pass in CI. Any other failure is real.
- "deprecated function" warnings during `make all` are expected and harmless.
- The Rust proxy (`proxy/`) is not needed for telnet play; it builds natively on macOS
  with `cargo build -p proxy` if you later want browser-client access.
