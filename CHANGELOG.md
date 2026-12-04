# Changelog

Releases of this fork (Xboarder56/edge-o-matic-3000). Upstream history is in the git log.

## 2.1.1 (in development; test builds 2.1.1-dev.N)

WebSocket API additions. Nothing is removed or renamed; existing clients work unchanged (checked
with the new contract test against reply shapes recorded from 2.1.0).

- **Readings rate per client:** `{"streamReadings": {"hz": N}}` (1-50) instead of the fixed ~15 Hz;
  `true` keeps ~15 Hz. Readings are now sent once per new control-loop sample, so a fast client gets
  every sample (~35 Hz measured) and never duplicates. Verified on hardware: 5, 10, 15, 30 Hz
  requests measured 5.0, 10.0, 15.0, 30.2 Hz.
- **`info`** reports `apiLevel`, `features`, `readingsMaxHz` and `maxFrame`.
- **Error codes:** failed commands add a `code` string next to `error`/`errno`.
- **`getWiFiStatus` and `getSDStatus`** (documented before but missing) now exist; `wifiStatus`
  reports the real IP and signal strength and a `connected` flag; `sdStatus` size is in MB as
  documented, plus `sizeBytes`.
- **Frame limit:** inbound frames over 4 KB get a `frame_too_large` error and the connection closes
  (previously any size was allocated).
- **`getState`** reports `recording` (true while an SD-card recording runs; feature
  `recordingState`).
- **`readings` frames carry everything a recording row has, and say which sample they are**
  (`info.features`: `readingsFull`). New fields, about 110 bytes more per frame: `seq` (number
  of the control sample; a gap means samples you were not sent), `sampleMs` (time of the sample;
  `millis` stays the send time), `threshold` (the limit in effect, with a plugin's offset, as in
  the recording), `detectMode` (`R`/`S`, as in the recording), `ctl` (`running`, `cooldown` or
  `resuming`) with `ctlLeftMs` (cooldown time left, random extra included), and `trough` (the low
  point squeezes are measured from). Nothing about the frame rate or the control loop changes.
- **The `orgasm_denial` event says why** (`denialReason`): `"reason": "limit"` when arousal was
  over the limit, `"earlyStop"` when the Early Stop setting stopped the motor on a squeeze still
  rising. Plugins get the event exactly as before.
- **New command `pluginInstall`**: puts a plugin on the SD card over the WebSocket, in pieces
  of 2 KB, so plugins can be installed and updated without taking the card out
  (`tools/plugin_install.py <device-ip> plugin.json`). The file takes the old one's place only
  when it is complete and checked (size up to 48 KB, checksum, well-formed JSON nested at most 24
  deep, the right `"name"`, and a read-back from the card); until then, and after any error, the
  plugin installed before stays. The device shows a message and sends a `plugin_installed`
  event; the plugin loads at the next restart. Refused while automatic or plugin mode is
  running or the motor is on, and during a firmware update. There is no prompt on the device.
- **New commands `logList` and `logGet`**: list the recordings on the SD card and download
  them over the WebSocket, 2 KB at a time with a checksum on every piece, so a recording can be
  fetched without taking the card out (`tools/recording_download.py <device-ip> --latest`).
  Only `.csv` files in the card's top folder can be read. Downloads wait until the card is not
  needed: refused while automatic or plugin mode is running, the motor is on, or a recording
  is being written. The list works at any time.
- **New command `configSchema`**: describes every setting (key, type, default, smallest and
  largest value, choices, unit, help text), so an app can build its settings screen from the
  device instead of from a list of its own. It is generated from the definitions the firmware
  itself uses, so it cannot fall behind when a setting is added. It comes in pages of at most
  3 KB (four with help texts, two without). It never contains the value of a setting; the Wi-Fi
  password is marked `"secret": true`. `tools/ws-stress/ws_contract.py --schema` checks it
  against `configList`.
- **New setting `remote_console_enabled` ("Remote Console" in the Networking menu), off by
  default, and the `serialCmd` command it switches on.** With it on, a program on your network
  can run a few **read-only** console commands over the WebSocket: `help`, `echo`, `pwd`, `ls`,
  `cat`, `system tasklist`, `system time`, `config list`, `config get`. Everything else is
  refused: commands that change something, the I2C commands, `run`, output to a file. The Wi-Fi
  password is sent as `********`; a file with a private key, or one that is not text, is not sent.
  Note that the WebSocket has no password: while it is on, anyone on your network can read the
  text files on the SD card.
  The setting can be changed only at the device, in the menu or in `config.json` on the SD card
  (`"remote_console_enabled": true`). `configSet` refuses it (`"code": "local_only"`) and so does
  a plugin's `set_system_config`; `configSchema` marks it `"localOnly": true`.
  `tools/ws-stress/ws_contract.py --serial` checks the setting, every refusal and the commands.
- `system tasklist` (console) printed a free-stack column that was never filled in; it now
  shows each task's least free stack. `config list` no longer leaks memory when it cannot print.
- **Deeply nested messages are refused** (`"code": "nesting_too_deep"`) instead of parsed.
  More than 8 levels of `{`/`[` in one message never happens in a real command (they use two),
  but by the size of the parser's stack frames about 25 levels would overflow the server task's
  stack and restart the device (not tried on a device). The connection stays open.
- A reply the device has no memory left to build now comes back as `"code": "no_memory"`
  instead of crashing, and the command is not run. Replies are built in one block of memory of
  their own size; a 3 KB reply used to need about 9 KB for a moment. `info` reports the nesting
  limit as `maxDepth`. Messages over 512 bytes are logged to the serial port by size and first
  characters only, and anything that names `wifi_key` in any spelling is logged by size only.
- `tools/ws-stress/ws_contract.py`: API contract and readings-rate test; `--marks` checks the
  `mark` command, `--limits` the frame-size and nesting limits, `--readings` the new readings
  fields (and the denial reason, if a denial happens while it runs), `--plugin-install` what
  `pluginInstall` refuses (it installs nothing), `--logs` the recording list and download
  (read-only).

Edging. **Early Stop: new setting `arousal_early_stop`, off by default** (Edging Settings:
"Early Stop"): stop the motor as soon as the squeeze in progress would take arousal over the
limit, instead of at its peak. Only the decision to stop (and to stay stopped) changes; the
arousal value itself is worked out as before. In simulation a squeeze from rest stopped the motor
0.19 to 0.44 s sooner; not yet tried on a person. It can add a denial for a squeeze that would
only just have stayed under the limit, and the arousal value in a denial event can be below the
limit. See doc/Configuration.md, "Early Stop".

**Limit Floor: new setting `arousal_limit_floor_percent`, off (0) by default** (Edging Settings:
"Limit Floor", 0-100 in steps of 5). A plugin can lower the limit for a session with an offset
(`set_arousal_threshold_offset`); until now it could take it down to 10 whatever your Arousal
Limit. With a floor, the limit in use never goes below that percentage of the Arousal Limit: at
50, a plugin can halve it and no more. It does not limit an offset that raises the limit, and it
does not hold back the knob, the menu or a plugin that changes the Arousal Limit itself. With 0
nothing changes (the control simulation prints the same bytes as before, with and without plugin
offsets). See doc/Configuration.md, "Limit Floor". Not yet tried on a device.

**Calibrate Limit** (Edging Settings, under "Arousal Limit"): measures your resting pressure,
noise and squeeze size and suggests an Arousal Limit (squeeze size x the new setting
`calibrate_limit_percent`, default 100; config file and API only). Manual mode only; eight
seconds at rest, three squeezes, and an optional three-second motor check that runs only if you
press RUN and stops at any button, mode change, motor command or control lock. Nothing changes unless you
press APPLY, which sets and saves the Arousal Limit and returns to Edging Settings. `getState`
reports the last result as `calibration` (feature `calibration`). See doc/Configuration.md,
"Calibrating your limit". Not yet tried on a device.

Recording. **New setting `record_auto_sessions`, off by default** (Edging menu: "Auto CSV
Record", config file or `configSet`): starts an SD-card recording each time automatic mode starts
and ends it three minutes after the return to manual. Recordings started or stopped by
hand from the menu are left alone.

- **Post-roll.** An automatic recording keeps running for three minutes after you return to
  manual, then ends by itself, so that what follows the stop is recorded (an orgasm can last
  about two minutes). Switching back to automatic in that time continues the same recording.
  "Stop Recording" still ends it at once. It ends without a message (the record icon goes out),
  because a message would appear minutes later and take the next button press.

- **Marks in recordings.** A mark is a note in the recording's `events` column (`mark1` to
  `mark9`; the CSV header is unchanged). **New setting `record_knob_marks`, off by default**
  (Edging menu: "Knob Marks"): while a recording is running, a click of the knob on the main
  screen writes `mark1` instead of opening the main menu, and holding the knob for half a second
  opens the main menu. Without a recording, a click opens the menu as before. The knob LED goes
  white for a moment to confirm a mark. New WebSocket command `{"mark": N}` (1-9; feature `mark`)
  does the same from a client, and every mark is sent to `streamEvents` subscribers as a `mark`
  event.
- A recording started by `record_auto_sessions` no longer shows "Recording started": that
  message stayed until a button was pressed and took the press, and turning the knob did nothing
  until then. The record icon shows that a recording is running. Starting one by hand still shows
  it.

Control loop timing. Arousal decay, the motor ramp, the orgasm detector's baseline and the clench
boost now follow real time instead of the number of control-loop passes, at the speed measured on
2.1.0 with the default settings. Saved settings keep their effect.

- **`update_frequency_hz` other than 50** (config file or `configSet` only, no menu entry): the
  setting now only sets how often the pressure is read. Decay and ramp no longer change with it,
  so a device with another value behaves as it would at 50. Compared with 2.1.0 the motor ramp is
  faster above 50 (at 100, a ramp setting of 60 took about 120 s and now takes about 85 s) and
  slower below 50 (at 34, about 61 s before and about 85 s now).
- Arousal starts at 0 at power-on instead of jumping to the resting pressure, and stops at 65535
  instead of wrapping around.
- **New setting `od_auto_rezero_ms`, off (0) by default** (Orgasm Settings: "Auto Re-zero", with
  Off, 1 min, 2 min and 5 min; any time from 30 s in the config file or `configSet`): un-sticks
  the orgasm detector. The detector measures clenches against the resting pressure; once the
  resting pressure has moved up (re-inflating, a change of position) it can stay in its "detected"
  state for the rest of the session and report nothing more. With a value of 30000 or more
  (120000 is a good value) it re-zeroes on the current pressure after that many ms off the old
  resting level, once the pressure has been steady for 10 seconds. It does not affect the motor or
  edging. **Known side effect when on:** if an orgasm lasts longer than the set time and its
  contractions pause for about 10 seconds or more (or `od_recovery_ms` plus 1 second, if that is
  longer) and then resume, the detector takes them for a new event. It reports extra
  `EVT_EDGE_START` events, at least one and one for each contraction that relaxes fully before the
  next, and a second `EVT_ORGASM_START` if it recognises a regular series again. A larger value
  makes that less likely. Leave it off if a plugin counts those events.
  `od_auto_rezero_before_orgasm` also applies it before an orgasm has been reported.

Settings renamed during the test builds keep their values. A config file from an earlier
2.1.1-dev build that still uses an old name is read as the new one: `arousal_peak_gate` is
now `arousal_peak_min_amplitude`, `arousal_trough_relax_s` is `arousal_drift_follow_s`,
`arousal_count_rising` is `arousal_early_stop`, `od_rebaseline_ms` is `od_auto_rezero_ms` and
`od_rebaseline_all_states` is `od_auto_rezero_before_orgasm`. The value gets the same range
checks as under the new name; if a file has both names, the new one is used. The old name
leaves the file at the next save. Before, an old name was ignored and the setting went back to
its default.

Documentation: [`doc/Configuration.md`](doc/Configuration.md) explains every setting, how
edging and the orgasm detector relate, what the timing settings mean in practice and the stuck
detector. [`examples/config.json`](examples/config.json) now lists every setting at its default. The
help text for `update_frequency_hz` and `od_clench_arousal_boost_amount` is corrected.

Bluetooth accessories. A Bluetooth accessory disconnecting (switched off, battery empty, out of
range) no longer risks a crash. Its driver used to be torn down by the Bluetooth stack while the
plugin was still sending to it; the teardown and the plugin's `disconnect` handler now run on the
plugin task, after everything else has finished with the accessory. Disconnecting from the
Connected Accessories menu is safe even if the accessory has already gone. Turning Bluetooth off
in the Networking menu, or choosing Check for Updates, now disconnects connected accessories
first ("Disconnecting accessories..."); losing the connection is what stops an accessory that
runs patterns on its own. If one won't disconnect, it says so ("Couldn't disconnect accessories.
Try again.") and leaves Bluetooth on. It waits only until the accessories are gone, and gives
up after as long as a connection can take to drop (about 3.5 seconds, at most 10). If there
are accessories to wait for, the motor is stopped and the device switches to manual mode first,
because edging control pauses while it waits. Check for Updates still stops the motor and
switches to manual once the update screen opens.
In 2.1.0, turning Bluetooth off stopped it under the running plugins, which could crash, and the
Update menu asked you to disconnect them yourself.
Two rare cases after a pairing that got no answer from the Bluetooth stack are closed as well.
A connection that came up late, after the device had stopped waiting for it, could stay counted
as connected, so that Bluetooth would not turn off and Check for Updates refused until a restart;
connections are now tracked one by one and each ends exactly once. And small amounts of memory
were never returned: 64 bytes for such an attempt, and about 300 bytes when a connection closed
while a transfer to the accessory was still unanswered.
Connecting to a device that has the name of a supported accessory but offers no services crashed
the firmware (as did running out of memory while its services were being listed); it now ends with
"Unable to find suitable driver." And a connection attempt could wait for ever if the stack could not start
reading a service's characteristics; it now fails.

Messages on screen. A message can come from the menus, a plugin, the web API or the serial
console at the same moment. One could replace another before it was read, or be drawn half
written. Now each waits its turn: a message stays until you dismiss it, and one that arrives
meanwhile from somewhere else is shown next. The message of an operation in progress
("Connecting...") still appears at once; a message it covers comes back afterwards. A message
with a word longer than 40 characters (a long name in a plugin error, for example) wrote past
the end of its line buffer; long words are now split over lines. A message sent with the TS-code
display command is shown as it is; a `%` in it used to be read as a format instruction.

Stop button. The stop button on the main screen now always stops the motor, even while a message
is showing. Before, the first press only closed the message and the motor kept running. Other
buttons still only close the message.

Plugin runtime (mt-actions). An event raised from inside a running handler runs when that
handler has finished. A text argument made while the handler ran (by `concat`, `to_string` or a
host function) was gone by then; it now travels with the event. The firmware's own events carry
numbers only, so no shipped plugin was affected. A plugin for which memory runs out while it
loads is now not loaded ("Failed to load plugin" in the log); before, it was loaded with parts
missing and could misbehave or crash when its events ran.

Memory. Each loaded plugin takes 316 bytes less: the queue for events a plugin raises from inside
its own handler is now made when the first such event comes, not with the plugin. A plugin's
settings list takes about a tenth of the memory it did (28 bytes and the texts per setting instead
of 350 to 450 bytes): 2.9 KB less for smart-lock, 2.2 KB for the Lovense Max driver, 2.0 KB for the
Coyote driver, 1.4 KB for sensitivity-per-denial. Settings behave as before. With both changes
smart-lock takes 23.8 KB once loaded, where it took 27.0 KB (figures from a model of the device's
memory, not measured on a device). A third change is in the code but is not built into this
version, until it has been tested on a device: the several hundred small parts of a loaded plugin
(actions, arguments, conditions, names) taken from a few larger blocks instead of one block each.
It would save another 2.6 KB for smart-lock, 1.6 KB for the Coyote driver and 0.9 KB for
sensitivity-per-denial. A build turns it on with the flag `-DMTA_LOAD_ARENA=1`. A plugin's file is
now closed before the plugin is parsed, not after it is loaded, which leaves about 130 bytes more
free at the point where loading needs the most; and a file whose size cannot be read is skipped
with an error in the log. Passing an event to the plugins no longer takes and frees a block of
memory each time (it did on every pass of the main loop, for `tick`).

Example plugin. [`examples/plugins/adaptive-limit`](examples/plugins/adaptive-limit) is an example of
a plugin that lowers the limit a little while edges come quickly and gives it back when they stop,
within bounds, for the session only. It is not installed and not part of a release, is off until
enabled, and is meant to be used with a Limit Floor. It has been run on the plugin runtime on a
computer, not on a device.

HTTPS server (`use_ssl`, off by default). The server's task was started with the plain server's
4 KB stack instead of the 10 KB the TLS server asks for, because our settings were copied over
the TLS defaults. It now keeps the larger stack. Not tried on a device; with `use_ssl` off nothing
changes.

Serial console (test builds only). The `tasklist` command showed 0 as every task's least free stack
("High W") and as the total; it now shows the real figures.

Setting limits. Turning the main-screen knob (or a plugin's "adjust arousal limit" action) now
stops raising the Arousal Limit at 2048, the menu's maximum; it never lowers a higher value set in
the config file or over the API. `od_clench_arousal_boost_amount` is limited to 0-50 like the menu
(a config file could hold any value, and a large one made one clench an instant denial).

Pressure smoothing. A change to `pressure_smoothing` made over `configSet`, from a plugin or the
console (there is no menu entry) now takes effect on the next control tick instead of after a
restart. An edit to `config.json` is read at start-up, as before. The new averaging window starts
filled with the current average, so the average carries on without a jump. If the device is too
short of memory for the new window it keeps the old one and logs a warning. With the value
unchanged it behaves as before.

## 2.1.0 (2026-12-02): first stable release of this fork

**Community firmware, not an official Maus-Tec release.** This is the Xboarder56 fork of the
Edge-o-Matic 3000 firmware, based on Maus-Tec's 2.1.0-rc.1. Please report problems on this
repository, not to Maus-Tec support. It uses the same version numbers as Maus-Tec's firmware, so
going back to official firmware is a manual reflash.

This release includes everything from 2.1.0-rc.2 to rc.6 (sections below) and the changes in this
section. In short, since 2.1.0-rc.1:

- **Stability:** the HTTP/WebSocket server no longer locks up (rc.2), boot no longer freezes
  (rc.5), bad settings can no longer crash the device, and a failed Bluetooth connection no longer
  freezes it.
- **Updates:** a bad update rolls back on its own, SD installs handle errors and allow a retry,
  the motor and accessories stay stopped during an update (rc.6), and online updates work with
  Bluetooth on. A separate test update channel carries numbered test builds.
- **Memory:** much more free memory (lowest during boot 5.7 KB to 47.7 KB with three plugins).
- **Bluetooth:** two accessories can stay connected; pairing a second one no longer drops the first.
- **Plugins:** HTTP(S), Bluetooth GATT and byte/crypto helpers (rc.4); a session-only threshold
  offset, starting automatic mode and the denial count (this release).
- **WebSocket API:** state snapshot, denial reset, button lock, plugin triggers, connected devices
  and more events (rc.3, rc.5).
- **Recordings:** correct CSV columns, saves every 15 seconds, and a column marking edges, denials,
  orgasms and mode changes; average pressure works again.

**Verified on hardware (EOM3K):** online updates (rc.5 to rc.6, and test builds with Bluetooth on
and three plugins), confirmation of a new image after 30 seconds, the memory figures above,
invalid settings sent over WebSocket being ignored without a crash, average pressure, and plugin
loading. **Not yet verified on hardware:** two Bluetooth accessories at once, rollback after a reset
in the first 30 seconds, an SD install failure and retry, the motor stop in the Update menu, and
the recording event markers.

**Known issues:**
- A Bluetooth accessory disconnecting can, rarely, crash the device (its driver is freed while
  still in use).
- While controls are locked (including a lock set over WebSocket), the buttons, stop included, are
  ignored; hold BACK+OK for 5 seconds to unlock.
- The firmware download does not check the server's host name.
- Wi-Fi stops reconnecting after 5 failed attempts until the device restarts.
- The control loop runs at about 33 Hz while decay, ramp and baseline constants assume 50 Hz.

Changes since 2.1.0-rc.6:


### Memory

- **Much more free memory, measured on the device with three plugins (Lovense, smart-lock,
  sensitivity-per-denial).** The ESP-IDF heap debugging options are now off: light heap
  poisoning, which added guard bytes to every allocation, and heap tracing, which nothing used.
  The lowest free memory during boot went from 5.7 KB to 47.7 KB (plugin loading no longer
  nearly runs out), plugins keep about a quarter less (smart-lock 38.5 KB to 28.7 KB), and free
  memory with Wi-Fi on rose from about 73 KB to about 89 KB (about 54 KB with Bluetooth on, up
  from about 40 KB). The trade-off: heap buffer overruns are no longer caught at the next free
  of that memory.
- **Online updates work with Bluetooth on.** Check for Updates now pauses Bluetooth for the update
  (it already requires that no Bluetooth accessory is connected) and starts it again if you leave
  the menu without updating, so you no longer need to turn Bluetooth off first. Measured before
  this change with three plugins and Bluetooth on: the update check succeeded, but the download's
  HTTPS connection ran out of memory. Verified on the device: with Bluetooth on, Check for Updates
  downloaded and installed dev.7, the device restarted with Bluetooth back on, and the update was
  confirmed after 30 seconds.
- The `eom3k-debug` build turns heap debugging back on through a small overlay, `sdkconfig.debug`
  (light heap poisoning and heap tracing). Use it when chasing a heap corruption or leak: a buffer
  overrun then stops the device with `CORRUPT HEAP: Bad tail at 0x...` when that memory is freed.
  Release and test builds are unchanged.
- Bluetooth start and stop are now safe to repeat. Switching Bluetooth on in the Networking menu
  when there is not enough memory now says so instead of risking a halt, and switching it off
  when it never started (for example skipped at boot for low memory) no longer crashes.

### Plugin API

- **`start_automatic_control()`** (`motor:write`): switches the device to automatic edging, for
  example to start the next round after a plugin held motor control. Returns 1 on success, 0 if
  refused (during a firmware update).
- **`set_arousal_threshold_offset(offset)`** (`arousal:write`): adjusts the arousal threshold for
  the current session only, such as lowering it after each denial. Edging decisions, orgasm
  detection, the arousal bar marker and recordings use the saved threshold plus the offset
  (minimum 10). The offset is never saved to the SD card and resets when the device returns to
  manual mode. `get_arousal_threshold()` still returns the saved setting.
- **`get_denial_count()`** (`arousal:read`): the denial counter shown on the edging screen.

### Test builds

- New **test update channel** for trying changes on a device without making a release. Point
  `remote_update_url` at `https://xboarder56.github.io/edge-o-matic-3000/test` to get every test
  build. Builds run on each push to a `feature/**` branch or on demand, and are numbered so each one
  is offered as an update: `2.1.0-rc.6.dev.44` after rc.6, `2.1.1-dev.44` after 2.1.0. The
  stable channel (the default address) still changes only on releases, and releases also move
  test-channel devices to the release. See README, "Update channels and test builds".
- Feed publishing now replaces only its own channel and stops if it cannot read the current site,
  so publishing one channel never removes the other. Concurrent publishes (a release and a test
  build) cannot overwrite each other, and a release can no longer be dropped by a queued test build.
- Test builds now carry their test version in the image's app descriptor too, so the boot log and
  the SD-card update list show `2.1.0-rc.6.dev.N` instead of the `git describe` name. A version
  longer than the descriptor's 31 characters fails the build instead of being cut short.
- Local incremental builds keep the app descriptor version current: when the version changes
  (`EOM_VERSION` set or cleared, a new commit), the build now reconfigures CMake automatically
  (`bin/pio/app_version_stamp.py`). Before, the descriptor could keep an earlier version until a
  clean build. Builds where the version is unchanged are not slowed down.
- A channel only moves forward: a version that is not newer than the one already offered is not
  published (for example a re-run of an old build, or a tag that finishes after a newer one), so
  devices are never offered an older build.

### Changes

- The serial log no longer shows the Wi-Fi password. WebSocket messages that carry settings
  (`configList` replies, `configSet` commands with `wifi_key`) are logged by size only.
- The Update menu item is called **Check for Updates** again (rc.6 named it "Stop & check
  updates"). Selecting it still stops the motor and wired accessories and saves an active
  recording before checking, as in rc.6.

### Bugs Fixed

- **Settings can no longer crash the device.** A setting with the wrong type in `config.json`, in
  the WebSocket `configSet` command, from the console or from a plugin is now ignored with a
  warning in the log instead of crashing the device. A non-text value for a text setting such as
  `{"hostname": 5}` crashed it, and in `config.json` that meant a crash at every boot. Text that
  is too long for its setting is now rejected rather than stored without an end marker, so a
  Wi-Fi key or hostname is never silently cut short or corrupted. A number that does not fit its
  setting (such as a motor speed of 300) is rejected rather than wrapping around.
- Settings are kept within usable ranges: `sensitivity_threshold` 10 or more,
  `update_frequency_hz` 1-100 (0 stopped edging entirely), `pressure_smoothing` at least 1,
  minimum motor speed no higher than the maximum, the rhythmic interval maximum no lower than
  its minimum, percentages 0-100, times not negative, and modes limited to their defined values.
- A `config.json` that is not valid JSON now falls back to the defaults directly, without first
  running the config file updates on nothing.
- WebSocket `configSet` no longer shows "Your config file has updated to work with this
  version" and saves twice on every change. It also no longer sends an invalid
  `sensor_sensitivity` straight to the sensor; the checked value is applied instead.
- **Average pressure works again.** It was always 0: the smoothing buffer was allocated but never
  connected (and its memory leaked). With "Use average values" turned on, edging compared 0
  against the threshold, so arousal never built up. The average now also shows in WebSocket
  readings (`pavg`), recordings (`avg_pressure`), the plugin `get_pressure_average()` and the
  pressure icon. Its sum no longer overflows with large `pressure_smoothing` values. Changing
  `pressure_smoothing` still takes effect after a restart.
- **Two Bluetooth accessories can stay connected.** Pairing a second accessory used to disconnect
  the first: a newly scanned device started with connection handle 0, and the pre-connect
  "disconnect" then hit handle 0, the first accessory's connection. That disconnect also used a
  reason the Bluetooth controller does not accept (0x16), which made pairing fail with error 530.
  Scanned devices are now marked as not connected, are never disconnected before connecting, and
  disconnects use a valid reason.
- A failed Bluetooth connection no longer freezes the device. The pairing screen waited forever
  for a connection that failed; it now gets the failure (shown as "Failed to connect: <code>")
  and the device keeps running.
- Plugins now hear the switch to manual made by Update > Check for Updates. The menu switches to
  manual while plugin events are paused for the update, so plugins missed it; closing the menu
  now sends the current mode again. Without this, smart-lock did not end a game (and unlock) and
  a plugin tracking a session kept stale state.
- Switching from plugin control to automatic mode (for example with the WebSocket `setMode`
  command) now restarts the vibration mode from its start speed. Before, edging resumed with the
  cooldown or ramp state left over from before the plugin took control.

## 2.1.0-rc.6 (2026-11-27): update safety and recordings

**Update safety and recordings release.** Firmware updates are now safer: a bad update rolls back
to the previous version on its own, failed SD installs leave the device working and allow a
retry, and the motor and wired accessories stay stopped while an update runs. SD recordings get
correct CSV columns, regular saves to the card, and a new column marking edges, denials,
orgasms and mode changes.

Includes everything from 2.1.0-rc.2 through rc.5. Clients, plugins and settings work unchanged.

**After updating:** leave the device on for 30 seconds after its first boot on rc.6. That
confirms the update. Turning it off sooner makes it boot the previous version again, and you can
simply install the update again.

### Firmware updates

- A newly installed image stays eligible for rollback until the main loop has run responsively
  for 30 seconds. Confirmation works offline and without an SD card. A reset before confirmation
  lets a rollback-enabled bootloader return to the previous valid image.
- SD installs now reject missing, incomplete, and oversized images, release resources on errors,
  and allow a retry. Successful SD and online installs restart automatically after a
  three-second notice.
- The Update menu now opens with "Stop & check updates". Selecting it pauses plugins, console
  and WebSocket commands, and plugin event delivery. It then stops the motor, switches to
  manual control, sends an immediate halt (`S00`) to wired TS-code accessories, and saves an
  active recording before checking for updates. Motor speed and automatic modes stay locked
  out until you leave the menu, including after a failed install. Bluetooth accessories have no
  common stop acknowledgement, so the menu asks you to stop and disconnect them first.

### Recordings

- SD recordings now include raw pressure immediately after `millis`, so all 12 CSV values
  match their column headings. Classic serial output keeps its existing format.
- Recordings buffer samples in RAM and write and sync them to the SD card every 15 seconds.
  Stopping a recording saves the final partial batch immediately. A power loss between saves
  can lose the current batch.
- SD recordings have a new last column, `events`, that marks the sample where something
  happened: `edge`, `orgasm`, `denial`, `permit`, and mode changes (`mode_manual`,
  `mode_auto`, `mode_plugin`). The first row names the mode the recording started in. Several
  events in one sample are separated by `|`, and the column is empty otherwise. Existing columns
  keep their positions, and classic serial output is unchanged.

### Technical Stuff

- CI: radio settings lock (`tools/radio_lock.py`, `tools/radio-config.lock`). The build and
  release workflows fail if a Wi-Fi/Bluetooth TX power or PHY setting changes, in
  `sdkconfig.defaults` or in the effective build config, or if any source calls runtime
  radio power, country or protocol APIs. The values are Maus-Tec's (`CONFIG_ESP_PHY_MAX_TX_POWER=20`,
  reduced TX power on, PHY calibration as shipped).
- `data_logger_init()` now runs at boot; it registers the recording event markers.

### Verification

- Firmware builds with no new warnings; the radio settings lock passes.
- Host tests of the SD recording writer: every sample written with CSV rows matching the
  headings, the 15-second write and sync cadence, stop and restart, recovery from allocation and
  sync failures, unchanged classic serial output, and event markers on the right rows (markers
  from before a recording are dropped; re-selecting the same mode adds none).
- Host test of the update gate: running work drains before update mode starts, new work is
  refused during it, and a timeout returns the device to normal operation.
- On hardware (EOM3K, Lovense and smart-lock plugins loaded): online update from 2.1.0-rc.5
  through the release feed downloaded and verified the 1.38 MB image; after the restart rc.6
  logged "Updated firmware confirmed after 30 seconds of main-loop activity" and stayed on rc.6
  across a further reset.
- Not yet verified on hardware: rollback after a reset during the first 30 seconds, SD install
  failure and retry, the update-menu motor and accessory stop, and recording event markers.

### Known issues

- With large plugins loaded, online updates need Bluetooth turned off first (Networking, then
  Enable Bluetooth; it takes effect immediately, and you can turn it back on after the update).
  With Bluetooth on, about 40 KB is free and the HTTPS certificate check runs out of
  memory (`PK verify failed`), which shows as no update found. This also applies when updating
  from rc.5 to rc.6. Updating from the SD card is not affected.
- Updating from rc.5: rc.5 stays on "Update successful" after installing and does not restart.
  Restart the device yourself; rc.6 then starts and confirms itself after 30 seconds.

## 2.1.0-rc.5 (2026-11-24): boot fix and remote control

**Boot fix and remote control release.** Fixes devices freezing on the boot screen, gets
Bluetooth running again with several large plugins loaded, and adds WebSocket commands for
remote control and automation: a state snapshot, denial reset, button lock, plugin triggers and
a list of connected Bluetooth devices, plus new events.

Includes everything from 2.1.0-rc.2 through rc.4. Existing clients and plugins work unchanged;
the only visible change for them is that the arousal events now carry the arousal level instead
of 0. Release assets: the app image is now named after the release
(`eom3k-firmware-2.1.0-rc.5.bin`); online updates find it automatically.

### New Features

- **`getState`**: one snapshot of mode, motor, arousal, threshold, denials, button lock, plugin
  control, orgasm detection, radios and free memory, so a client can resync right after
  connecting.
- **`resetDenials`**: resets the denial counter, like "Reset Denial Count" on the device.
- **`setLock`**: locks or unlocks the device buttons and encoder remotely, with a reason. Holding
  BACK+OK for 5 seconds always unlocks.
- **`pluginList` and `pluginEvent`**: list loaded plugins and trigger a feature plugin's
  `remote_*` handler (for example `remote_release`). A plugin decides what is remotely callable by
  naming handlers `remote_*`.
- **`getDevices`**: Bluetooth devices currently connected through a driver plugin.
- **New events** (plugins and `streamEvents`): `lock_changed` (also for the escape hatch),
  `config_changed` (after settings are saved), `edge_start` (orgasm detection starts tracking a
  sustained clench, while armed; registered before but never fired). `streamEvents` also gets
  `device_connect` / `device_disconnect` with the device and plugin name.

### Bugs Fixed

- **Device froze on the boot screen after connecting to Wi-Fi.** Starting Wi-Fi before the HTTP
  server (so plugins load first) made the server's own IP-event handlers register for the first
  time, so the web server was started twice; the second start failed to bind and
  `ESP_ERROR_CHECK` halted the CPU. The duplicate handlers are removed, starting the server is
  idempotent, and a server that fails to start (for example a missing HTTPS certificate) is now
  logged instead of halting the device.
- **Device froze on the boot screen when plugins left too little memory for Bluetooth.** NimBLE
  asserts if it cannot allocate its buffers. With three plugins (Lovense, Coyote and a ~30 KB
  feature plugin) only 16 KB was left. Bluetooth now has room again (see Technical Stuff), and if
  less than 50 KB is free when it would start, it is skipped with a "Bluetooth off: low memory"
  message instead of freezing.
- **The HTTPS private key was printed to the serial log** when HTTPS was enabled. Only its size is
  logged now.
- **Menus redrew at the tick rate in automatic mode.** Speed changes no longer force a full UI
  redraw; the stats page still updates on every change, and Stop/manual commands still redraw.

### Changes

- `orgasm_denial`, `orgasm_permit` and `orgasm_start` carry the arousal level as their value
  (plugins and `streamEvents`), instead of 0.
- Driver plugins also receive `orgasm_denial`, `orgasm_permit`, `orgasm_start` and `edge_start`.

### Technical Stuff

- Boot order: plugins load, then `wifi_manager_init()` (creates the default event loop), then
  `http_server_init()`. Wi-Fi now initializes after plugins, so plugin parsing gets the larger
  heap, as the rc.4 notes intended.
- `esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT)` at boot: the controller runs BLE only,
  so the Classic Bluetooth memory (15 KB) goes back to the heap before plugins load.
- Wi-Fi TX buffers are dynamic (`CONFIG_ESP32_WIFI_DYNAMIC_TX_BUFFER`, 32, the ESP-IDF default)
  instead of 16 static buffers, which kept ~26 KB reserved at all times.
- Heap on an EOM3K with three plugins: 101 KB free before Wi-Fi, 58 KB before Bluetooth, about
  20 KB after (Bluetooth takes ~38 KB). Boot logs heap before Wi-Fi and before/after Bluetooth.
  Plain plugin HTTP fits; HTTPS (52 KB) does not with this plugin set, and neither does the
  online update (HTTPS): remove large plugins before updating over the internet, or update from
  the SD card or over USB.
- `device_connect` / `device_disconnect` are sent straight to WebSocket clients rather than through
  the event manager: they fire on the Bluetooth host task, where plugin handlers could deadlock.
  Bound devices are kept in a small mutex-protected table for `getDevices`.
- `pluginEvent` handlers run on the web server task, like plugin events triggered by `setMode`.
- The deprecated `CONFIG_TCP_SND_BUF_DEFAULT` / `CONFIG_TCP_WND_DEFAULT` aliases in
  `sdkconfig.defaults` now match the rc.4 values (5760).
- `mt-actions`: `gen_plugin_api.py` also scans event registrations in the actions directory, so
  `plugin-api.json` lists the Bluetooth and HTTP events (16 events). Runtime unchanged.
- New `src/api/state.c`; test script `tools/ws-stress/ws_rc5.py`.

### Verification (on hardware, EOM3K)

| Test | Result |
| --- | --- |
| Boot with Lovense, Coyote and smart-lock plugins, Wi-Fi and Bluetooth on | Boots; Bluetooth starts; ~20 KB free afterwards (rc.4 + boot-order change froze on the boot screen) |
| Boot without an SD card | Boots |
| `ws_rc5.py`: getState, nonce, resetDenials, setLock + lock_changed, pluginList, pluginEvent errors, getDevices, config_changed | 15/15 pass |
| rc.2/rc.3 network tests (API, 30 connect cycles, stalled reader + latency, 10-session flood) | All pass, worst round trip 0.74 s, no resets |
| Online update rc.4 → rc.5 from the device (GitHub feed, renamed image) | Works with only the Lovense plugin loaded (83 KB free). With all three plugins (~20 KB free) the update check fails (`mbedtls_ssl_setup` -0x7F00, out of memory) and the menu hides "Update via Internet" |
| Connecting a Bluetooth device | Not re-tested in this release |

## 2.1.0-rc.4 (2026-11-24): plugin HTTP and Bluetooth

**Plugin HTTP and Bluetooth release.** Plugins can now make HTTP and HTTPS requests (for example
to release an OpenSmartTimer), read characteristics, subscribe to notifications and set up
encrypted links on Bluetooth devices, and use byte and crypto helpers (SHA-256, HMAC-SHA256,
random bytes, hex). Plugins also load much more reliably at boot, and long-lived WebSocket
subscribers survive Wi-Fi/Bluetooth coexistence backpressure without dropping.

Includes the 2.1.0-rc.2 network stability fix and the 2.1.0-rc.3 API fixes. Existing plugins
work unchanged: everything new is opt-in through new permissions (`net:http`, `ble:read`,
`ble:notify`, `ble:secure`). Plugin author reference: `doc/PluginHostAPI.md`.

### New Features

- **HTTP and HTTPS requests from plugins** (`net:http`). `http_request` returns at once and the
  result arrives as the `http_response` event; JSON responses can be read by path
  (`http_json_string`, `http_json_int`). Custom headers, JSON or form bodies, and an option to skip
  TLS certificate checks for self-signed devices. One request at a time.
- **More Bluetooth for driver plugins.** Write to a chosen characteristic, read characteristics,
  subscribe to notifications or indications, encrypt and bond (LE Secure Connections, "Just
  Works"; bonds are kept across restarts), and negotiate a larger packet size.
- **Byte and crypto helpers** for building and checking binary frames: SHA-256, HMAC-SHA256,
  random bytes, hex conversion, and little/big-endian integer packing.

### Bugs Fixed

- **Long-lived WebSocket clients (such as Magical Wardrobe) getting disconnected every few minutes
  (`code=1006`).** `_send_frame_nonblocking` previously closed a client session immediately on any
  non-blocking `EAGAIN` or partial write. With a 2,896-byte default TCP send buffer, a single
  2.4 GHz Wi-Fi retransmission (~1.5 s RTO) or Bluetooth scan coexistence window filled the send
  buffer with ~12 readings frames and kicked healthy subscribers off. Transient `EAGAIN`
  backpressure now drops the superseded broadcast frame cleanly and only disconnects a peer whose
  send buffer stays full continuously for 5 seconds; partial writes finish their remaining bytes
  within 350 ms so WebSocket framing is never corrupted.
- **WebSocket `setMotor` / `setMode` commands (Allow Orgasm, Stop, manual speed) not updating the
  OLED screen or Bluetooth/accessory drivers.** `cmd_edging_set_motor` previously called
  `eom_hal_set_motor_speed` directly without notifying `orgasm_control`, dispatching
  `EVT_SPEED_CHANGE`, or requesting a UI redraw, and `orgasm_control_set_output_mode` / `configSet`
  did not trigger a UI redraw when `arousal == 0`. As a result, remote Allow Orgasm, Stop, and
  manual speed commands never updated Bluetooth driver plugins (such as Lovense) or wired Maus-Bus
  accessories, left the OLED mode/speed bar frozen until arousal changed, and desynchronized
  `orgasm_control`'s cached speed across Auto/Manual transitions. Manual motor changes now go
  through `orgasm_control_set_motor_speed` (clamped to `0..255`), redraw the UI immediately, and
  dispatch `EVT_SPEED_CHANGE` safely from the main control tick.
- **Plugins failing to load at boot.** Plugins were loaded after Wi-Fi and Bluetooth started,
  when memory is lowest; parsing a plugin briefly needs several times its file size, so with a
  few plugins installed the device fell to under 100 bytes free and later plugins failed with a
  "Failed to parse plugin JSON" error. Plugins now load before the network starts (lowest point
  during boot ~22 KB instead of ~0).
- **Plugin settings stuck at a limit.** If a plugin's default value lay outside the range it
  declares, the first change snapped the setting to the limit and it could never get back. For
  the Lovense driver (`max_level` default 20, declared max 5) the vibration level could not be
  raised above 5 again. The setting's range now includes the plugin's default and the saved value.

### Technical Stuff

- `CONFIG_LWIP_TCP_SND_BUF_DEFAULT` and `CONFIG_LWIP_TCP_WND_DEFAULT` raised from `2896` (2 MSS) to
  ESP-IDF's standard `5760` (4 MSS); lwIP allocates send pbufs dynamically only while data is
  unacknowledged in flight, so static/idle RAM is unchanged. `websocket_open_fd` enables
  `TCP_NODELAY` on WebSocket client sockets, and `_send_frame_nonblocking` tracks
  `client->stall_since_ms` (`WS_CLIENT_STALL_TIMEOUT_MS = 5000`) and completes partial frame tails
  via `select()` (`WS_PARTIAL_SEND_TIMEOUT_MS = 350`).
- New `src/actions/http.c`, `src/actions/bytes.c`; Bluetooth extensions in `src/actions/ble.c`
  and `src/drivers/plugin_driver.c`. NimBLE callbacks only queue results; plugins get them on the
  plugin task like every other driver event.
- HTTP requests run on a short-lived worker task at the lowest priority, so a TLS handshake never
  delays the main loop or Bluetooth drivers. Plain HTTP never follows redirects (one to HTTPS
  could exceed the memory that was checked); HTTPS follows up to 3.
- Memory, measured on an EOM3K: plain HTTP ~15 KB, HTTPS to an internet host (GitHub Pages) more
  than 42 KB. Requests are refused unless 12 KB (HTTP) or 52 KB plus a 20 KB block (HTTPS) is
  free, so **HTTPS only runs with one small plugin loaded** (the Lovense driver alone leaves
  ~57 KB); plain HTTP is the practical choice for devices on your network. HTTPS also waits while
  a Bluetooth device is connecting.
- mbedTLS dynamic buffers were tried and left off: they lower the HTTPS handshake peak (~39 KB),
  but re-allocating the 16 KB receive buffer for every record fragmented the heap and the
  1.4 MB online update failed partway through. TLS keeps fixed buffers, as in upstream.
- Bond storage (`ble_store_config_init`) is now enabled. Encryption is only started when a plugin
  calls `ble_secure`, so other devices connect exactly as before.
- Each plugin load logs the free heap afterward.
- `tools/plugin-tests/` holds the test plugins and scripts used below.

### Verification (on hardware, EOM3K)

| Test | Result |
| --- | --- |
| Plain HTTP: GET, POST with JSON body and header, 404 error body, 6 KB body (capped), busy/invalid arguments | All correct; 30/30 requests in a loop across two hosts |
| HTTPS: GitHub Pages verified (with redirect), self-signed with verification on / off | 200 and JSON parsed / rejected (`-0x2700`) / 200 (development build with dynamic TLS buffers; with the final fixed buffers HTTPS needs 52 KB free and was not re-run) |
| Online update over the internet (test feed, then the real `firmware.bin` from GitHub) | Downloaded 1.38 MB, verified, rebooted into the new slot |
| Update from SD card (`update.bin`) | Works |
| SHA-256, HMAC-SHA256 (RFC 4231 #1), byte packing | Match reference values |
| DG-Lab Coyote 3 (zero output): write to `150A`, MTU, subscribe `150B`, read battery, B1 notifications, 30 B0 frames at 100 ms | All working |
| Lovense Hush with the unchanged driver | Works as before |
| rc.2/rc.3 network tests (API, 30 connect cycles, stalled reader, 10-session flood) | All pass |
| Boot with 4 plugins (Lovense, smoke test, two test plugins): lowest free heap | ~22 KB (76 bytes when loaded after the network, as before) |

## 2.1.0-rc.3 (2026-11-23): API and update fixes

**API and update fixes.** Standard WebSocket keepalive and close now work, clients can subscribe
to device events (denials, edges allowed, orgasm detected, mode changes), `streamReadings: false`
works, and online updates now come from this fork instead of Maus-Tec.

Includes the 2.1.0-rc.2 network stability fix. Existing clients keep working unchanged: the new
features are opt-in, and existing readings fields are unchanged.

### New Features

- **Device events over the WebSocket API.** Send `{"streamEvents": true}` to receive events as
  they happen, using the same names as plugin events:
  `{"event": {"name": "orgasm_denial", "value": 0, "millis": 123456}}`.
  Events: `orgasm_denial`, `orgasm_permit`, `orgasm_start`, `mode_set` (which also carries
  `runMode`). Send `{"streamEvents": false}` to stop. Clients that don't subscribe see no change.
- **Denial count in readings.** Readings now include `denials`, the count shown on the device's
  edging screen (since boot or the last "Reset Denial Count").

### Bugs Fixed

- **WebSocket pings were never answered.** Clients that send standard keepalive pings (most
  WebSocket libraries do by default) timed out and disconnected, so integrations had to turn
  pings off and guess whether the device was still there. The device now replies to pings and
  completes the close handshake, so closing a connection takes milliseconds instead of the
  client's close timeout.
- **`{"streamReadings": false}` did nothing.** Any value turned streaming on. `false` now stops
  readings (system status updates continue).
- **Online updates pointed at Maus-Tec's service.** The Update menu sent the device serial number
  to Maus-Tec, and a future official release could have replaced this fork's firmware. Online
  updates now use this fork's release feed, and the serial number is no longer sent. Devices
  still on the old default address are switched automatically; a custom `remote_update_url` is
  kept. Set `remote_update_url` to `""` in `config.json` to turn online update checks off.
- **Sending `setMode` with a non-text value could crash the device.** It is now rejected with an
  error.
- **Online update checks leaked a connection each time.** The HTTP client is now cleaned up.

### Technical Stuff

- The WebSocket URI handler no longer requests control frames
  (`handle_ws_control_frames = false`), so esp_http_server replies PONG to PING and CLOSE to
  CLOSE (RFC 6455).
- New broadcast flag `WS_BROADCAST_EVENTS`. `api_broadcast_events_init()` registers event-manager
  handlers that queue events through the rc.2 non-blocking broadcast path. Pending broadcast work
  is capped at 8 (was 4) so events aren't crowded out by readings.
- Update feed: `remote_update_url` defaults to `https://xboarder56.github.io/edge-o-matic-3000`
  (GitHub Pages, published by the release workflow): `version.txt` holds the latest version, and
  the index is JSON with the release's `firmware.bin` as the `image` asset. Feed requests verify
  TLS certificates and ignore redirect response bodies. Config file version 5 (migration
  `migrate_to_5`) replaces only the exact old default.
- `tools/ws-stress/ws_rc3.py` checks the new API behavior against a live device.

### Verification (on hardware, EOM3K)

| Test | Result |
| --- | --- |
| Ping answered with pong | 15 ms |
| Close handshake | 17 ms (2.1.0-rc.2: client close timeout) |
| Client keepalive pings every 1 s for 6 s | Connection stays up |
| `streamReadings` true / false | 43 readings in 3 s / 0 after stop |
| `streamEvents`: subscribed, unsubscribed, after `false` | Events delivered / none / none |
| `setMode` with number, null, object | Rejected (`errno 1`), device keeps running |
| rc.2 regression tests (30 connect cycles, stalled reader, 10-session flood) | All pass, worst round trip 0.37 s |
| Config migration from rc.2 | Old Maus-Tec URL replaced |

## 2.1.0-rc.2 (2026-11-23): network stability fix

**Network stability fix release.** This fixes the EOM3000 locking up and becoming unreachable when
too many web or app connections are opened, and the device freezing (screen, buttons, arousal
sensing and motor control) while a connected client is slow or has gone to sleep.

Based on 2.1.0-rc.1 and built entirely from this fork (reconstructed `mt-actions` runtime plus
mirrored dependencies). Everything else behaves the same as 2.1.0-rc.1.

### Bugs Fixed

- **Device stops accepting connections after a few uses (network stability fix).** Every web or
  app connection that closed leaked a network socket. With only 6 sockets available, the device
  refused all new connections after about two connect/disconnect cycles and stayed unreachable
  (also breaking update checks) until it was power-cycled. Sockets are now released on close.
- **Device freezes while a client is connected (network stability fix).** Sensor readings were
  streamed to clients from the main control loop using blocking sends. A client that stopped
  reading (phone asleep, browser tab in background, flaky Wi-Fi) froze the main loop for up to
  5 seconds per update, which stalled the UI, buttons, arousal detection and motor control.
  Broadcasts now run on the web server's own task and never block the main loop. A client that
  can't keep up is disconnected instead of waited on.
- **Possible crash when a client disconnects during a broadcast.** The client list was changed
  by the web server while the main loop was iterating over it. It is now only accessed from one
  task.

### Technical Stuff

- `websocket_close_fd` now calls `close()`. When an httpd `close_fn` is installed,
  esp_http_server does not close the socket itself. Previously `accept()` failed with
  `ENFILE (23)`.
- `websocket_broadcast` serializes the payload and queues it with `httpd_queue_work`. Frames go
  out as a single non-blocking send (`MSG_DONTWAIT`). On a short or failed send the session is
  closed with `httpd_sess_trigger_close`. Readings broadcasts are coalesced (one pending at most),
  and pending broadcast work is capped at 4.
- TCP keepalive on client sockets (10 s idle, 5 s interval, 3 probes) frees slots held by peers
  that vanished without closing.
- `lru_purge_enable` is on, so a new client replaces the least recently used session when all
  slots are full, instead of being refused.
- `CONFIG_LWIP_MAX_SOCKETS` raised from 6 to 10 and `max_open_sockets` from 3 to 4, leaving sockets
  free for outbound connections (OTA, HTTP client). Handler send/recv timeouts are bounded
  (3 s / 5 s).

### Verification (on hardware, EOM3K, against 2.1.0-rc.1)

| Test | 2.1.0-rc.1 | 2.1.0-rc.2 |
| --- | --- | --- |
| Repeated connect, command, disconnect | Fails from the 3rd connection (`accept` ENFILE) | 30/30 succeed |
| Client subscribes to readings, then stops reading (40 s) | Broadcasts block ~6 s each; device and other clients stall | Stalled client disconnected immediately; other clients' worst round trip 0.27 s |
| 10 simultaneous sessions dropped abruptly | n/a (already wedged) | No lockup; responsive within 0.3 s |
| Sessions opened / closed over the run | Sockets leaked on every close | 91 / 91 |
| Free heap before / after | n/a | 44.2 KB / 43.6 KB (no leak) |

## 2.1.0-rc.1 (fork baseline)

Upstream MausTec 2.1.0-rc.1, built from this fork with the reconstructed `mt-actions` v1.3.2
(Xboarder56/mt-actions) and self-hosted dependency mirrors. No functional changes from upstream.
