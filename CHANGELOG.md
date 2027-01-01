# Changelog

## 2027-01-01

**If you downloaded the bridge before this date, update it before your next firmware
update.**

### Fixed

- The bridge could drop a piece of the firmware while the app was uploading it. By default
  it blocks a few upgrade commands, but it looked for them inside the firmware data too,
  where random bytes can look like one. Now it checks only the headers of the messages.

  This happened in one of two logged Goggles N3 updates. The goggles noticed the missing
  piece and asked for it again, and the update succeeded. If your update completed, you
  don't need to repeat it.

### Changed

- Corrected the notes on how an N3 update travels, in
  [`docs/how-it-works.md`](docs/how-it-works.md).

### How to update

1. Close DJI Assistant 2. Don't do this during a firmware update.
2. Get the new version and rebuild the bridge:

   ```sh
   cd dji-linux-assistant
   git pull
   sh bridge/build.sh
   ```

   If you downloaded a ZIP, download it again and build in the new folder. If you build in
   a container, use the [container command](README.md#building-the-bridge-in-a-container)
   in place of `sh bridge/build.sh`.
3. Start the app as usual with `scripts/run.sh`. If it says that a bridge already listens
   on the port, the old one is still running: close the app, stop it with
   `pkill djibridged`, and start again.

You don't need to run `setup.sh` again: the DLL inside the bottle, the app and the udev
rules have not changed.

If you can't rebuild now, start the old version with `ALLOW_UPGRADE=1 scripts/run.sh`. This
turns the block off, so nothing is dropped.

To see if it happened to you, look for `!! BLOCKED` in the bridge log. `run.sh` prints the
log's path when it starts. The log holds the goggles' serial number, so don't share it.

## 2026-12-30

- First release.
