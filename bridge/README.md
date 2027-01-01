# The USB bridge

```
DJIService.exe → libusb0_dji.dll (this shim, 32-bit) → 127.0.0.1:47320 → djibridged (Linux) → libusb-1.0 → goggles
```

DJI Assistant 2 reaches the goggles through a user-mode **libusb-win32** DLL
(`libusb0_dji.dll`). Under Wine that path is a dead end: DJI's kernel driver
(`libusb0_device.sys`) can't load, and Wine's own WinUSB stack exposes a different
API than the DLL expects. So this bridge replaces `libusb0_dji.dll` with a shim that
forwards the `usb_*` calls over a local TCP socket to a small native Linux daemon
(`djibridged`) that opens the goggles with the system's own libusb-1.0.

## Build

Toolchain: `gcc` + `libusb-1.0` dev headers (daemon) and `i686-w64-mingw32-gcc`
(the 32-bit DLL + test tool). See `build.sh` for per-distro install commands.

```sh
sh build.sh        # → out/djibridged, out/libusb0_dji.dll, out/shimtest.exe
```

## Files

| File | What |
|---|---|
| `djibridged.c` | the Linux daemon: owns `2ca3:0020` via libusb-1.0, serves the shim, logs DUML traffic |
| `duml.h`, `dumltest.c` | finds the DUML frames in what the app writes, and its test (`build.sh` runs it) |
| `shim.c`, `shim.def` | the Wine-side `libusb0_dji.dll`: libusb-win32 ABI → TCP to the daemon |
| `usb0dji.h` | DJI's `libusb0_dji` struct layout (device path 1024 B, handle 0x21c B) the DLL reads directly |
| `proto.h` | the tiny request/reply protocol between the shim and the daemon |
| `shimtest.c` | `shimtest.exe` — a standalone test of the shim against `--fake` or a real device |

## Running

```sh
out/djibridged --log bridge.log      # start before the app; --port N, --fake, --allow-upgrade
```

- **The log records the goggles' serial number — don't share it.**
- Known DUML upgrade commands (command set 0, `0x07`–`0x0b`) are dropped unless
  `--allow-upgrade` is given. Note the **DJI Goggles N3 does not need this**: its
  firmware upgrade runs over a different DUML channel (`0x2a` bulk) that the bridge
  passes through. Only frame headers are checked, never the data inside a frame. The
  whole write with such a command is dropped, and the app is told it was sent; the log
  says `!! BLOCKED`. The block is a best-effort guard for other products /
  deliberate experiments; other upgrade paths (another command set, FTP over the
  RNDIS network interface) are not blocked.
- `--fake` makes a loopback device for `shimtest.exe`. `SIGUSR1`/`SIGUSR2` on the
  daemon simulate an unplug/replug and a gapless re-enumeration.
- `DJIBRIDGE_PORT` (shim) and `--port` (daemon) must match if you change the port.

Reverse-engineered for interoperability only. Not affiliated with or endorsed by DJI.
