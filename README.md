# Edge-o-Matic 3000

Firmware for the Edge-o-Matic 3000 automated edging device.

## About this fork

Upstream (`MausTec/edge-o-matic-3000`) no longer accepts contributions, and its
`mt-actions` plugin runtime submodule was deleted, which left the firmware unbuildable.
This fork keeps it buildable and self-hosted:

* `lib/mt-actions` -> [Xboarder56/mt-actions](https://github.com/Xboarder56/mt-actions):
  a verified reconstruction of mt-actions (v1.3.3 from 2.1.1, plus thread-safety fixes for
  Bluetooth accessories; see that repo for how it was validated).
* Maus-Tec-hosted dependencies are mirrored here. The exact commits the release pins are
  protected by an `eom3k-v2.1.0-rc.1` tag in each fork:
  [eom-hal-dist](https://github.com/Xboarder56/eom-hal-dist) (precompiled HAL),
  [ts-code](https://github.com/Xboarder56/ts-code),
  [mt-accessory-common](https://github.com/Xboarder56/mt-accessory-common),
  [tlibmp](https://github.com/Xboarder56/tlibmp).
* Third-party submodules (u8g2, semver.c, wasm-micro-runtime) still point at their upstreams.
* CI builds on every push and weekly (to catch a vanished dependency early). Tags `v*`
  publish a GitHub Release and update both update channels (see below) with the app image (`eom3k-firmware-<version>.bin` since 2.1.0-rc.5,
  `firmware.bin` before), `bootloader.bin`, `partitions.bin` and `plugin-api.json`. The app image
  is what USB flashing writes at `0x10000` and what the on-device updater downloads.

This is community firmware, not an official Maus-Tec release: report problems here, not to
Maus-Tec support.

### What's different from upstream

The full list, with details, is in [CHANGELOG.md](CHANGELOG.md). For device owners,
[doc/UserGuide.md](doc/UserGuide.md) explains what this fork adds and how to use it. The main points:

**2.1.0** (stable)

* **Stability:** the HTTP/WebSocket server no longer locks up, boot no longer freezes, a bad
  setting (in `config.json`, over WebSocket or from a plugin) is rejected instead of crashing the
  device, and a failed Bluetooth connection no longer freezes it.
* **Updates:** a bad update rolls back on its own, SD-card installs handle errors and can be
  retried, the motor and accessories stay stopped during an update, and a separate test channel
  carries numbered test builds (below).
* **Memory:** much more free memory, enough to run several plugins.
* **Bluetooth:** two accessories can stay connected; pairing a second no longer drops the first.
* **Plugins:** HTTP(S) requests, Bluetooth reads, notifications and encryption, byte and crypto
  helpers, a session-only threshold offset, and access to automatic mode and the denial count
  ([doc/PluginHostAPI.md](doc/PluginHostAPI.md)).
* **WebSocket API:** a state snapshot, denial reset, button lock, plugin triggers, connected
  devices and more events ([doc/WebSocket.md](doc/WebSocket.md)).
* **Recordings:** correct CSV columns, a save every 15 seconds, an events column (edges, denials,
  orgasms, mode changes), and working average pressure.

**2.1.1** (in test builds)

* **Edging timing:** decay, ramp and detector timing follow the real clock, so the feel no longer
  changes when the device is busy (screen, Wi-Fi, SD logging). Profiles tuned on 2.1.0 feel the
  same.
* **Orgasm detector:** optional Auto Re-zero un-sticks a detector stuck after a lasting pressure
  change (a re-inflated plug, a change of position).
* **Edging:** optional Early Stop (stops as soon as a squeeze would cross the limit, instead of
  after it peaks) and Calibrate Limit (measures your rest level and squeezes and suggests an Arousal
  Limit; nothing changes without your OK).
* **Recordings:** optional automatic recording of every automatic session (with three minutes
  after it ends), marks set with a knob click or over WebSocket, `recording` in the WebSocket
  state, and download over the network (`python3 tools/recording_download.py <device-ip>`).
* **Bluetooth:** an accessory disconnecting no longer crashes the device, and turning Bluetooth
  off or checking for updates disconnects accessories first.
* **Safety:** the stop button on the main screen works even while a message is showing.
* **Web page:** the device serves its own control page at `http://<device address>/ui`: live
  chart, mode and motor, every setting, recordings, plugins, diagnostics, and a STOP button on
  every page ([doc/WebUI.md](doc/WebUI.md)).
* Every setting is documented in [doc/Configuration.md](doc/Configuration.md).

### Update channels and test builds

Devices check the address in `remote_update_url` (in `config.json`) for updates:

| Channel | `remote_update_url` | What it offers |
|---|---|---|
| Stable (default) | `https://xboarder56.github.io/edge-o-matic-3000` | Releases (`v*` tags) only |
| Test | `https://xboarder56.github.io/edge-o-matic-3000/test` | Every test build, and each release |

Test builds come from the `Test build` workflow: automatically on every push to a `feature/**`
branch, or on demand from the Actions tab for any branch. Each is numbered by its workflow run
and sorts after the release it was built on (`tools/dev_version.py`):

* after `v2.1.0-rc.6`: `2.1.0-rc.6.dev.44`, newer than rc.6 and older than rc.7
* after `v2.1.0`: `2.1.1-dev.44`, newer than 2.1.0 and older than 2.1.1

So a device on the test channel is offered each new build, and then the next release. A channel
only moves forward: publishing a version that is not newer than the one already offered (a re-run
of an old build, a branch behind the newest tag) is refused, so devices are never offered an older
build. A deliberate rollback needs `FEED_FORCE=1`. Test builds
are not GitHub Releases; the latest test image is hosted next to the test feed and replaced by the
next one. A device that has a test build installed will not be offered an older stable release
when switched back to the stable channel; it moves on at the next release (or flash a release over
USB).

### Building

Requirements: git, Python 3.11, about 2 GB of disk for the PlatformIO ESP-IDF 4.4.6 toolchain,
and **a checkout path without spaces** (ESP-IDF 4.4 refuses to build from one, even through a
symlink).

```sh
git clone --recurse-submodules https://github.com/Xboarder56/edge-o-matic-3000.git
cd edge-o-matic-3000
python3.11 -m venv .venv
.venv/bin/pip install platformio
.venv/bin/pio run -e eom3k                 # -> .pio/build/eom3k/firmware.bin
.venv/bin/pio run -e eom3k -t upload       # flash over USB (app only)
.venv/bin/pio device monitor -b 115200     # serial console
```

The firmware version comes from `git describe` (`bin/pio/build_flags.py`). Building exactly
on a tag in a detached checkout gives e.g. `2.1.0-rc.1+HEAD`; commits after a tag add
`+<sha>`. Tag your own releases with a SemVer suffix, e.g. `v2.1.0-rc.1.xb.1`.

Plugins go on the SD card as `/plugins/<name>/plugin.json`, by hand or over the network with
`python3 tools/plugin_install.py <device-ip> plugin.json` (2.1.1); see
[eom-plugins](https://github.com/MausTec/eom-plugins) and [mt-sdk](https://github.com/MausTec/mt-sdk).
This fork adds plugin functions for HTTP(S) requests, Bluetooth reads/notifications/encryption and
byte/crypto helpers: see [doc/PluginHostAPI.md](doc/PluginHostAPI.md).

## Getting Started

Complete setup instructions and documentation are available at [maustec.io/eom](https://maustec.io/eom).

## Web Interface

Connect to your device at [link.maustec.io](http://link.maustec.io) for remote control and monitoring.

## Development

Built with ESP-IDF and PlatformIO. See [doc/](doc/) for technical documentation.

## License

MIT License — see [LICENSE](LICENSE) and [RELICENSING.md](RELICENSING.md).

---

**Edge-o-Matic** is a registered trademark of Maus-Tec LLC.

The Bluetooth® word mark and logos are registered trademarks owned by Bluetooth SIG, Inc.
and any use of such marks by Maus-Tec LLC is under license.
