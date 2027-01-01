# dji-linux-assistant

Run **DJI Assistant 2** on Linux — to update or downgrade DJI goggles/drone
firmware — under Wine (via [Bottles](https://usebottles.com/)), with a small USB
bridge that makes the app actually see the device.

> [!IMPORTANT]
> **Not affiliated with DJI.** This is an independent, community interoperability
> project. It is **not** related to, authorized, endorsed, sponsored, or supported
> by SZ DJI Technology Co., Ltd. or any of its affiliates in any way. "DJI" and
> "DJI Assistant 2" are trademarks of their respective owner, used here only to
> describe what this project interoperates with. You download DJI Assistant 2
> yourself from DJI; **this repository ships no DJI software, firmware, or data.**
>
> Writing device firmware carries risk. Use at your own risk — see **Safety** below.
> No warranty (see `LICENSE`).

<p align=center>
   <img width="810" height="673" alt="image" src="https://github.com/user-attachments/assets/12806fe6-b037-4058-a994-fb029b8fc2a5" />
</p>


**Already downloaded it?** A bug fixed on 2027-01-01 could drop a piece of the firmware during
an update. See the [changelog](CHANGELOG.md) for how to update.

## What it does

DJI Assistant 2 is Windows/macOS-only. It talks to the goggles through a user-mode
**libusb-win32** DLL (`libusb0_dji.dll`), not a proprietary kernel driver — which is
the one thing that makes a Wine port practical. Under Wine, though, that DLL's usual
driver path is a dead end. This project:

1. runs the unmodified app in a Wine prefix (a Bottles bottle), and
2. replaces `libusb0_dji.dll` with a **shim** that forwards USB calls over a local
   socket to a tiny native daemon (`djibridged`) which opens the goggles with the
   system's own **libusb-1.0**.

With the bridge running, the app detects the goggles, lists firmware, exports logs,
and flashes firmware. See [`bridge/README.md`](bridge/README.md) for the mechanism
and [`docs/how-it-works.md`](docs/how-it-works.md) for the full write-up.

## Requirements

- Linux with **Bottles** installed as a flatpak (`flatpak install flathub com.usebottles.bottles`).
- A build toolchain for the bridge: `gcc`, `libusb-1.0` dev headers, and
  `i686-w64-mingw32-gcc` (32-bit MinGW-w64). Per-distro install commands are in
  [`bridge/build.sh`](bridge/build.sh) — **or** don't install anything and use the
  [dev container](#building-the-bridge-in-a-container) below.
- `sudo` once, to install the udev rules.
- The **DJI Assistant 2 installer**, which you download from DJI yourself.

### Building the bridge in a container

If you'd rather not add the toolchain to your host (or you're on an immutable/atomic
distro), build the bridge in the included dev container — it carries only the compilers.
The container **only builds** `bridge/out/*`; the Bottles/Wine/USB steps must run on the
host, so afterwards you run `setup.sh --skip-build` there.

- **VS Code / GitHub Codespaces:** open the repo and “Reopen in Container”. It builds
  `bridge/out/*` automatically on creation.
- **Docker directly:**
  ```sh
  docker build -t dji-bridge-build .devcontainer
  docker run --rm -v "$PWD":/workspace:z -w /workspace \
    --user "$(id -u):$(id -g)" dji-bridge-build sh bridge/build.sh
  ```
- **Podman (rootless) directly:**
  ```sh
  podman build -t dji-bridge-build .devcontainer
  podman run --rm -v "$PWD":/workspace:z -w /workspace \
    --userns=keep-id dji-bridge-build sh bridge/build.sh
  ```
  (The `:z` relabels the mount for SELinux hosts; drop it if your host doesn't use
  SELinux. Podman rootless uses `--userns=keep-id` instead of `--user` so the built
  files are owned by you.)

Then, on the host:
```sh
scripts/setup.sh --skip-build --installer "/path/to/DJI Assistant 2 ....exe"
```

## Quick start

```sh
git clone https://github.com/zoladkow/dji-linux-assistant
cd dji-linux-assistant

# build the bridge, create the bottle, install the app, swap the DLL, install udev rules
scripts/setup.sh --installer "/path/to/DJI Assistant 2 ....exe"   # a .zip of it also works

# every time you want to use it:
scripts/run.sh
```

`setup.sh` is re-runnable and skips steps already done; pass `--skip-install` if you
installed the app yourself in Bottles, `--skip-udev` to manage the rules yourself.
The udev rules live in [`udev/`](udev): device access for libusb, and a static
`192.168.60.1/24` on the goggles' RNDIS interface (NetworkManager left alone).

## Known issues

- **The window doesn't always repaint on its own.** Lists can stay on "loading",
  button icons or the confirmation dialog may not appear until you **move the mouse
  over the window, resize it, or change focus**. The content is drawn — Wine just
  isn't re-presenting its buffer to the compositor until an input/resize/focus event.
  It reproduces below the app (even native dialogs are affected), so it's a
  Wine↔XWayland presentation issue, not an app setting; `--disable-gpu`, CEF
  frame/occlusion flags, and a Wine virtual desktop did **not** fix it in testing.
  **Workaround:** nudge the mouse or resize the window. **Contributions welcome** —
  leads to try: Wine's native Wayland driver on a newer runner, a different
  compositor/WM, or a Wine build with the XWayland damage-tracking patches.

## Safety

- Firmware flashing is inherently risky. DJI goggles use **A/B slots**: an upgrade
  writes the *inactive* slot and only switches after verification, with a rollback
  path, so an interrupted upload leaves the running system intact — the real risk
  window is the slot switch and first boot. Don't disconnect or power off during that.
- Keep the goggles charged (they charge over the data USB-C while connected).
- The bridge log records the goggles' **serial number**. Don't share it.
- This tool does not bypass any protection; it only lets the official app reach the
  device over a supported user-mode USB path.

## License

GPLv3 — see [`LICENSE`](LICENSE). The bridge and scripts are original work;
DJI Assistant 2 is not included and is not covered by this license.
