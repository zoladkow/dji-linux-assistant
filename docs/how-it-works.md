# How DJI Assistant 2 works on Linux, and what it takes to run it

A reproducible write-up of why DJI Assistant 2 can run on Linux under Wine, what the
obstacle is, and how the bridge in this repository solves it. The working solution —
scripts and bridge source — is in this repo (`scripts/`, `bridge/`); this document is
the explanation behind it.

> Independent interoperability research. Not affiliated with, authorized, or endorsed
> by DJI. No DJI software, firmware, or data is included here. Findings were gathered
> by static analysis of a self-downloaded installer and observation of one person's
> own hardware. Serial numbers and any firmware contents are deliberately omitted.

## 1. The problem

DJI Assistant 2 is the official tool for updating and downgrading firmware on DJI
goggles (and other products). It ships only for Windows and macOS. Linux users — who
have no official updater — need another way, and a virtual machine with USB passthrough
is awkward and brittle during a flash.

## 2. The decisive discovery: the USB stack is user-mode libusb

Static analysis of the installer (Inno Setup; the app is Qt5 + an embedded Chromium /
CEF UI + an `app.asar`) shows the engine reaches USB devices through **user-mode
libusb**, not a proprietary kernel-IOCTL driver:

- It ships `libusb0.dll`, `libusb0_dji.dll`, and `libusb-1.0.dll`.
- `DJIService.exe` imports `libusb0_dji.dll` directly — a modified **libusb-win32**
  build. It uses only ~16 `usb_*` entry points (`usb_init`, `usb_open`, `usb_close`,
  `usb_bulk_read`, `usb_bulk_setup_async` / `usb_submit_async` / `usb_reap_async`, …).
- The bundled kernel drivers (`libusb0_dji.sys`, `libusb0_device.sys`) are the
  libusb-win32 family, installed by a `DriverSetup*.bat` — i.e. on Windows the device
  binds a libusb-win32 bulk driver, and the app talks to it entirely from user space.

That matters because a user-mode USB client can be bridged to Linux's own libusb
**without any Windows kernel driver at runtime**.

## 3. Why the naive Wine attempt fails

Install the app in a Wine prefix and the engine still finds no device:

- DJI's `libusb0_device.sys` won't load under Wine (`winedevice.exe` crashes on an
  unimplemented `ntoskrnl` entry point).
- Wine's own `wineusb.sys` + `libusb-1.0` load, but expose the **WinUSB** API, whereas
  DJI's user-mode `libusb0.dll`/`libusb0_dji.dll` expect the libusb-win32
  `\\.\libusb0-*` device interface (SetupAPI + `CreateFile` + `DeviceIoControl`).

So the kernel-driver route is a dead end, and there is no automatic fallback to
libusb-1.0 inside the app.

## 4. The fix: replace `libusb0_dji.dll` with a shim to a native daemon

```
DJIService.exe → libusb0_dji.dll (shim, 32-bit PE) → 127.0.0.1:47320 → djibridged (Linux) → libusb-1.0 → goggles
```

- **`djibridged`** (native Linux) opens the goggles (`2ca3:0020`) with the system
  libusb-1.0 and exposes a tiny request/reply protocol on localhost.
- **`libusb0_dji.dll`** (our 32-bit MinGW build, dropped into the app's engine folder
  in place of DJI's, original kept as `.dji-original`) implements the libusb-win32
  `usb_*` ABI and forwards each call over the socket.

ABI details that matter (the app reads these structs' fields directly, so layouts must
match DJI's build, which differs from stock libusb-win32):

- device path buffer is **1024 bytes** (stock libusb-win32 is 512); the handle struct
  is `0x21c` bytes.
- `usb_bus` / `usb_device` / config / interface / endpoint descriptors are **packed**.
- On Windows each DUML interface (the device exposes several vendor bulk interfaces,
  `MI_03`..`MI_07`) appears as its own `usb_device`; the app matches
  `config->interface[0].altsetting[0].bInterfaceNumber == 4`. The daemon therefore
  lists one logical device per DUML interface and uses interface 4 (IN `0x85`, OUT
  `0x04`).
- The app's write path submits each packet once, then `usb_reap_async(150 ms)` up to 5
  times, and cancels on the first timeout. DJI's own DLL behaves the same, so the
  bridge drops a slow write exactly where Windows would; the app's higher-level retry
  recovers (it repeats an unanswered command every ~160 ms).

## 5. Networking: the goggles' RNDIS interface

When connected, the goggles also present an RNDIS network interface and run an FTP
server at **192.168.60.2** with no DHCP server, so the host must assign itself
**192.168.60.1/24**. Two udev rules handle this (see `udev/`): one marks the interface
unmanaged so NetworkManager doesn't tear it down trying DHCP, the other assigns the
static address on connect. (For the DJI Goggles N3 this link turned out not to be used
for flashing — see below — but it is set up for completeness and for products/paths
that do use it, e.g. log export on some models.)

## 6. How a firmware flash actually travels (DJI Goggles N3)

Observed on a Goggles N3 upgraded through every step 01.00.0900 → 1000 → 1100 → 1300 →
1500:

- The app does **not** push the firmware over FTP/RNDIS as the strings suggested. It
  uploads the package's three files (the first is a `...zv300.cfg.sig`) through the bridge
  as **DUML file transfer, command set `0x00`, command id `0x2a`**, in frames of 998 bytes
  that carry 980 bytes of data each: about 227,000 frames for `0900` and 247,000 for
  `1500`. The app packs the frames back to back into USB writes of 2,048 bytes, so most
  writes start in the middle of a frame.
- The goggles report their progress by themselves with `0x00/0x42`, about once a second
  after the upload. `0x00/0x82` is not a progress query: the app sends it once a second for
  as long as it is connected, and the replies did not change during an update.
- The flow never uses the upgrade control commands (set 0, `0x07`–`0x0b`) that the bridge
  blocks by default, so `--allow-upgrade` is **not needed** for the N3. (The flag remains
  for other products or for deliberately gating experiments.)
- The first version of the bridge looked for those commands inside the firmware data too,
  where random bytes can look like one. In one of two logged updates it dropped a write that
  way; the goggles asked for the missing data again and the update succeeded. The bridge now
  follows the frames from write to write and only looks at their headers. With an older
  build, start it with `ALLOW_UPGRADE=1 scripts/run.sh`, or rebuild it.
- Sizes, counts and timing of two updates are in
  [OpenDJI's measurement note](https://github.com/LAP87/OpenDJI/pull/146).
- **A/B slots** make this safe: "Updating" writes the inactive slot, reboots into it
  around the mid-point, verifies, and reports complete — jumping to 100% after the
  reboot. An interrupted/failed upload leaves the running slot intact; the only real
  risk window is the slot switch and first boot.

## 7. What works, and the one rough edge

Working: device detection, firmware listing, log export, and full firmware
upgrade/downgrade, all through the bridge in its default mode.

Rough edge: **window repainting**. The app often doesn't present new content until the
mouse moves over the window, it is resized, or it loses/gains focus (lists stuck on
"loading", a confirmation dialog that appears only on resize). The content is drawn —
Wine isn't re-presenting its buffer to the Wayland compositor until an input/resize
event. It affects native dialogs too, so it is a Wine↔XWayland presentation problem,
not an app setting: `--disable-gpu`, CEF frame-scheduling/occlusion flags, and a Wine
virtual desktop did not fix it in testing. Workaround: nudge the mouse or resize.
Leads for a real fix: Wine's native Wayland driver on a newer runner, a different
compositor/WM, or a Wine build carrying XWayland damage-tracking patches.

## 8. Reproduce it

Environment used: Bazzite (Fedora Atomic), Bottles (flatpak) with a win64 "application"
bottle, a Proton/Wine-GE-class runner, DXVK on, Intel Xe GPU, Wayland desktop (the app
running through XWayland). Steps and code: `scripts/setup.sh`, `scripts/run.sh`, and
`bridge/` in this repository. You supply the DJI Assistant 2 installer yourself.
