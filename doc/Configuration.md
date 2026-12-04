# Configuration

Settings live in `config.json` at the root of the SD card. [`examples/config.json`](../examples/config.json)
lists every setting at its firmware default (Wi-Fi name and password are placeholders). You only
need the keys you want to change: missing keys keep their default, and out-of-range values are
clamped with a warning in the serial log.

Ways to change a setting:

- the on-device settings menu (the common ones; the help text there matches this page);
- the WebSocket `configSet` command ([WebSocket.md](WebSocket.md)), which saves to the SD card
  (every setting but `remote_console_enabled`, see "Remote Console" below);
- editing `config.json` on the SD card and restarting.

`$version` is the config file format. Leave it as it is: the firmware upgrades older files itself.

## How edging works

Two separate parts of the firmware read the pressure sensor:

1. **Arousal** drives the motor. Each squeeze (a pressure rise that falls back) adds its height to
   an arousal value, and arousal fades over time. In automatic mode, when arousal reaches
   `sensitivity_threshold` (the Arousal Limit), the motor stops: that is a denial. After the
   cooldown the motor starts again.
2. **The orgasm detector** (`od_*` settings) watches for an actual orgasm: a long clench or a
   regular series of contractions. It sends events (`EVT_EDGE_START`, `EVT_ORGASM_START`) to the SD
   card log, to plugins and to WebSocket clients. It does **not** stop or start the motor, unless
   `od_clench_arousal_boost` is on.

## Timing: what "seconds" mean

The control loop is set up for `update_frequency_hz` 50 (50 steps a second), but it really runs
about 35 steps a second (one step about every 28.4 ms, measured on a device). Every profile has
been tuned on that real speed, so this firmware keeps the effect of the settings below and times
them by the clock: a profile tuned on 2.1.0 feels the same, and a busy moment (screen on, Wi-Fi,
SD logging) no longer stretches them.

| Setting | What the number means in practice |
|---|---|
| `motor_ramp_time_s` | The ramp from `motor_min_speed` to `motor_max_speed` takes about **1.4 times** this value: 60 takes about 85 s. |
| `arousal_decay_rate` | Percentage of arousal kept per 1.42 s, about two thirds per second at the default 60. At low arousal it fades at least about **35 points per second**, whatever the value, so high values behave much alike. |
| `arousal_decay_mode` | `0` (default): the decay described above. `1`: plain exponential; the rate is exactly the percentage kept per second, with no minimum loss. Mode 1 makes arousal fade faster, so it needs re-tuning. |
| `od_clench_arousal_boost_amount` | Points added per loop step while a clench is detected, about 35 times per second. |
| `update_frequency_hz` | How often the control step runs, reading the pressure and updating arousal (1-100). At 50 it really runs about 35 times a second. Decay, ramp and the detector's timing no longer change with it: a device set to another value behaves as it would at 50. |

Settings in milliseconds (`cooldown_delay_ms`, `arousal_holdoff_ms`, all `od_*_ms`) were always real
time and are unchanged.

## Arousal and motor

| Setting | Default | Meaning |
|---|---|---|
| `sensitivity_threshold` | 600 | The Arousal Limit: arousal at which the motor stops. Lower stops sooner. 10-2048 from the menu and the main-screen knob; up to 65535 in the config file or over the API. |
| `motor_min_speed`, `motor_max_speed` | 10, 128 | Speed range of the automatic ramp (0-255). |
| `motor_ramp_time_s` | 30 | See the timing table. |
| `cooldown_delay_ms` | 1000 | Pause after a denial before the motor restarts. |
| `cooldown_random_ms` | 1000 | Up to this much random time added to each cooldown. 0 for none. |
| `arousal_holdoff_ms` | 1000 | After the motor restarts, arousal is not checked against the limit for this long. |
| `vibration_mode` | 1 | 1 Ramp/Stop (ramp up, stop at the limit), 2 Depletion, 3 Enhancement, 4 Pattern. |
| `pressure_smoothing` | 5 | Number of readings averaged, 1-255. A change over `configSet`, from a plugin or the console applies on the next control tick, without a restart. |
| `use_average_values` | false | Use the averaged pressure for arousal (smoother, slower). |
| `arousal_decay_rate`, `arousal_decay_mode` | 60, 0 | See the timing table. |
| `arousal_peak_min_amplitude` | 0 | Optional. Smallest squeeze height that adds to arousal. 0: one tenth of the Arousal Limit, as always. |
| `arousal_early_stop` | false | Early Stop. Stop as soon as the squeeze in progress would take arousal over the limit, instead of at its peak. See "Early Stop" below. |
| `calibrate_limit_percent` | 100 | "Calibrate Limit" (Edging Settings) suggests an Arousal Limit of this percentage of your measured squeeze. 25-300. Config file and API only, not in the menu. See "Calibrating your limit" below. |
| `arousal_limit_floor_percent` | 0 | Limit Floor (Edging Settings). How far a plugin may lower the limit for a session: never below this percentage of the Arousal Limit. 0-100; 0 is off. See "Limit Floor" below. |
| `arousal_drift_follow_s` | 0 | Optional. The low point squeezes are measured from slowly follows the pressure upward over this many seconds, so a slow drift (a plug settling) is not counted as a squeeze. 0 off; otherwise 5 or more. |

### Early Stop (`arousal_early_stop`)

A squeeze adds its height to arousal only when the pressure turns down again. So a squeeze that
takes arousal over the limit stops the motor at its peak, and the motor runs at full speed while
the squeeze builds. With `arousal_early_stop` on (Edging Settings: "Early Stop"), the motor
stops as soon as arousal plus the rise so far is over the limit. Off by default.

- A single squeeze is never stopped later: the old test (arousal over the limit) still applies
  at every step, and the new test is added to it. In simulation the first stop of a session was
  never later (20 of 20 runs) and a single squeeze never stopped later (18 of 18). Over a whole
  session, stops come sooner and there can be a few more; see the last point below.

- Only the decision to stop, and to stay stopped, changes. The arousal value itself (on the
  display, in recordings and in events) and the orgasm detector are worked out as before.
- In simulation a single squeeze from rest stopped the motor 0.19 to 0.44 seconds sooner: for a
  squeeze just over the limit, 0.13 s instead of 0.33 s after it began (fast squeeze) or 0.54 s
  instead of 0.77 s (slow squeeze). It has not been tried on a person.
- It adds stops. Arousal fades while a squeeze builds, so a squeeze can pass the test on its way
  up and still end just under the limit. Expect a few more denials, for squeezes that would only
  just have been let through.
- The rise counts only from the size that would be added at the peak
  (`arousal_peak_min_amplitude`, or a tenth of the limit), so small ripples do not stop the
  motor.
- The cooldown does not run out while a squeeze in progress is still over the limit by this test.
  If the pressure reading is stuck at its maximum after a rise, the motor therefore stays off until
  the pressure comes down.
- The arousal value in a denial event (`EVT_ORGASM_DENIAL`, `orgasm_denial`) and on the denial's
  row of a recording can be **below** the limit: it is the stored arousal, without the rise in
  progress.
- In Enhancement mode the response at the limit comes sooner in the same way.
- A stop earlier in a session moves the restart and the hold-off after it
  (`arousal_holdoff_ms`, during which arousal is not checked). A later squeeze can therefore
  fall into a hold-off that it would have missed, as it can with the setting off.

### Calibrating your limit

The Arousal Limit is in sensor counts, and how many counts a squeeze makes depends on the
person, the plug, how far it is inflated and `sensor_sensitivity`. **Calibrate Limit** (Edging
Settings, directly under "Arousal Limit") measures that and suggests a limit. It changes nothing
unless you press APPLY at the end.

It needs manual mode and the motor off; otherwise the menu item says "Switch to manual first."
or "Turn the motor off first." (STOP on the main screen does both). Wear the plug as you will in
a session. BACK leaves on every screen and changes nothing. Leaving, either way, returns to
Edging Settings.

The screens, in order:

1. **Start.** What is about to happen: 8 seconds at rest, then three squeezes, and the motor
   stays off unless you say so. START begins.
2. **1/3 Rest.** Stay relaxed for 8 seconds. A bar fills; the line below shows the pressure and
   the seconds left. Gives the resting pressure and the noise (the spread of the readings,
   leaving out the top and bottom 5 %).
3. **2/3 Squeeze 1 of 3** (then 2, then 3). Squeeze firmly and let go. "Rise 180 (needs 24)"
   shows the rise right now and the smallest one that counts; the last line lists the heights
   seen so far. A squeeze is a rise of at least four times the noise (and at least 15 counts)
   that comes back down. Each must come within 15 seconds. The squeeze size is the middle one of
   the three heights.
4. **3/3 Motor check** (optional). The screen says what RUN does: the motor on at
   `motor_max_speed` (shown as a percentage) for 3 seconds, to measure the noise it adds to the
   sensor. SKIP goes on without it. While the motor runs, the screen counts down and all three
   buttons read STOP: any button going down stops the motor at once, also while a message is on
   screen (the same press then dismisses the message, if it can be dismissed). It also stops if
   an app or plugin locks the controls, since a locked screen ignores the buttons. The motor is
   never started without that press of RUN.
5. **Result.** A list; turn the knob to see all of it:
   - "Suggested limit" = squeeze size x `calibrate_limit_percent` / 100, kept within 10 to 2048,
     and "Limit now". With the default 100, one firm squeeze from rest reaches the limit. APPLY
     makes it the Arousal Limit, saves it, and returns to Edging Settings on the "Arousal Limit"
     row with the message "Arousal Limit set to N."; BACK keeps the current one.
   - "! Sensor near its top": three squeezes on top of the resting pressure do not fit in the
     sensor's range (4095). Let some air out or lower `sensor_sensitivity`.
   - "! Noise high for limit": the noise is more than half of the smallest rise that counts at
     that limit (`arousal_peak_min_amplitude`, or a tenth of the limit), so noise could add
     arousal.
   - "! Detector not idle": after eight seconds at rest the orgasm detector should be idle. If
     it is not, its baseline is stuck (see `od_auto_rezero_ms` below).
   - Squeeze size, resting pressure, noise at rest and with the motor, and headroom (counts
     between rest and the top of the sensor range).

If something goes wrong (no squeeze within 15 seconds, a squeeze not let go, the mode changed),
the screen reads "Calibration stopped.", the reason, and "Nothing was changed."

What to know:

- The factor is a starting point, not a finding. Nobody has yet shown how a deliberate squeeze
  compares with the squeezes near an edge, and it will differ between people. Use the knob from
  there, and lower `calibrate_limit_percent` if the motor stops too late for you.
- The motor check stops by itself after 3 seconds, and at once if the mode is changed, the motor
  is given another speed, or an update starts (from a WebSocket client or a plugin as well). It
  always ends with the motor off.
- If a WebSocket client or a plugin changes the mode or turns the motor on during the other
  steps, calibration stops and says why. It does not touch a motor speed that it did not set.
- The squeezes are real squeezes to the rest of the firmware: arousal rises, and the orgasm
  detector and plugins see them.
- The numbers are written to the log, and `getState` reports the last result as `calibration`.

### Limit Floor (`arousal_limit_floor_percent`)

A plugin can move the limit for the length of a session without changing your setting: it gives
an offset, and the motor stops at the Arousal Limit plus that offset (the plugin function
`set_arousal_threshold_offset`). The offset is never saved and goes back to 0 on the return to
manual. Until now the only lower end was 10, whatever your Arousal Limit.

`arousal_limit_floor_percent` (Edging Settings: "Limit Floor", in steps of 5) sets a lower end
that follows your own setting: the limit in use never goes below that percentage of the Arousal
Limit. With an Arousal Limit of 600 and a floor of 50, a plugin can bring the limit down to 300
and no further, whatever offset it asks for. 100 means a plugin cannot lower it at all.

- **Off (0) by default.** With 0 everything is as before: same limit for every offset.
- It only holds an offset back from *lowering* the limit. An offset that raises the limit is not
  limited by it.
- It does not hold back changes to the Arousal Limit itself: the knob, the menu, the API, and a
  plugin that changes the saved limit (`set_arousal_threshold`, `increment_arousal_threshold`) work
  as before. The floor is a percentage of whatever the Arousal Limit is at the moment.
- It is a guard against a plugin that goes further than you meant, not against one written to get
  round it: a plugin with the permission to write system settings can change this setting too.
- Why have one: with a very low limit the motor stops at the first small squeeze and can stay
  stopped, because arousal no longer gets back under the limit. In the control simulation (four
  synthetic six-minute sessions replayed, not a person), a limit of 285 lowered by 250 stopped the
  motor once at the start of each session and never started it again. Held at 50 % (142), the
  motor ran for 58 % of the time with 89 stops; with no offset it ran 84 % with 61 stops.
- Set it before you enable a plugin that lowers the limit by itself. 50 is a reasonable start.

## Orgasm detector

How the detector works, what it changes (and that it does not decide denials), each menu item
with when to change it, and a tuned example: [UserGuide.md](UserGuide.md), "How orgasm detection
works". The keys:

| Setting | Default | Meaning |
|---|---|---|
| `od_detection_armed` | true | Send detector events (`edge_start`, `orgasm_start`) to recordings, plugins and apps. Off: the detector's columns are still recorded, nothing is reported. |
| `od_mode` | 0 | 0 Auto (rhythmic first, then sustained), 1 rhythmic only, 2 sustained only. |
| `od_arousal_gate_percent` | 70 | Detection only arms once arousal is at least this percentage of the Arousal Limit (half of it for a report by rhythm). 0 for always. |
| `od_sustained_threshold` | 200 | Pressure above the resting baseline that counts as a clench. |
| `od_sustained_fallback_ms` | 5000 | A clench this long counts as an orgasm (sustained path). |
| `od_sustained_dropout_ms` | 500 | Pressure below the threshold this long resets to idle. See the note below before raising it. |
| `od_peak_min_amplitude` | 40 | Smallest contraction counted on the rhythmic path. |
| `od_rhythmic_min_peaks` | 4 | Contractions in a regular series before it counts (1-8). |
| `od_rhythmic_interval_min_ms`, `_max_ms` | 500, 1200 | Allowed time between contractions. |
| `od_rhythmic_interval_variance_ms` | 200 | How regular the series must be. |
| `od_rhythmic_timeout_ms` | 1500 | No contraction for this long: back to the sustained path. |
| `od_relax_gate` | false | Relaxation rule (opt-in, for testing): a contraction counts toward the rhythm only if the pressure came back below the baseline + `od_relax_gate_counts` since the contraction counted before it. Orgasm Settings: "Relax Gate". |
| `od_relax_gate_counts` | 50 | The level for `od_relax_gate`, in sensor counts above the baseline (0-4095). Orgasm Settings: "Relax Gate Level". |
| `od_recovery_ms` | 3000 | Time back at the baseline after a detection before the detector is idle again. |
| `od_auto_rezero_ms` | 0 | Auto Re-zero: un-stick the detector, see below. 0 off; otherwise 30000 or more. Orgasm Settings: "Auto Re-zero" (Off, 1 min, 2 min, 5 min). |
| `od_auto_rezero_before_orgasm` | false | Also re-zero before an orgasm has been reported. |
| `od_clench_arousal_boost` | false | While a clench is detected, add to arousal (so a clench brings the stop sooner). This is the only way the detector affects the motor. |
| `od_clench_arousal_boost_amount` | 5 | 0-50. See the timing table. |

### Raising `od_sustained_dropout_ms`

A long clench counts as an orgasm once the pressure has been above `od_sustained_threshold` for
`od_sustained_fallback_ms` (5 seconds). `od_sustained_dropout_ms` is how long the pressure may dip
below the threshold in that time without the count starting again.

Above about 1000, the gaps between separate squeezes are bridged as well: steady, deliberate
squeezing (one squeeze a second or so, each taller than the threshold) then counts as one long
clench, and after 5 seconds the detector reports an orgasm (`EVT_ORGASM_START`) although there was
none. In simulation, six squeezes of 300 counts, one a second, were reported as an orgasm in 8 of
8 runs with 1300 and in none with 500. Keep that in mind if a plugin acts on orgasm events. The
event itself does not change the motor; `od_clench_arousal_boost`, if on, adds arousal during the
clench as it does for any long clench.

### A stuck detector and `od_auto_rezero_ms`

The detector measures clenches against your **resting pressure** (its zero point). While nothing is
happening, that zero point slowly follows the pressure up and down. Once the detector thinks a
clench has started, it holds the zero point (it may only move down), so that a long clench is not
mistaken for the new resting level.

If the resting pressure itself rises at that moment and stays up (the plug re-inflated, a change of
position, the plug settling), every later reading looks like a clench. The detector reports an
orgasm and then waits for the pressure to return to the old zero point, which never happens: it
stays in its detected state for the rest of the session and reports nothing more. Like a kitchen
scale zeroed with a light bowl that then gets a heavier one: it shows "weight added" forever.

This does not affect arousal, the motor or edging (unless `od_clench_arousal_boost` is on). It
silences the detector's events and its columns in recordings.

With `od_auto_rezero_ms` set (120000, two minutes, is a good value), once the pressure has stayed
off the old zero point that long **and** has been steady for 10 seconds (or `od_recovery_ms` plus
1 second, if longer), the detector re-zeroes on the current pressure and starts watching again. A
real orgasm does not stay steady for 10 seconds; a new resting level does.

Side effect when on: if a single orgasm lasts longer than that time, and its contractions pause
for about 10 seconds and then resume, the detector reports them as a new event (extra
`EVT_EDGE_START`, possibly a second `EVT_ORGASM_START`). A longer value makes that less likely.
Leave it off if a plugin counts orgasm events.

On the device it is **Auto Re-zero** in Orgasm Settings, after "Recovery Time": Off, 1 min,
2 min or 5 min. Any other time set in the config file or over the API (90000, say) stays as it
is: the input then opens on an extra row, "Keep 90 s", and the value only changes if you pick one
of the other rows. `od_auto_rezero_before_orgasm` is not in the menu.

## Recording

| Setting | Default | Meaning |
|---|---|---|
| `record_auto_sessions` | false | Start an SD-card recording (CSV, `log-<date>-<time>.csv` at the SD root) each time automatic mode starts from manual, and end it three minutes after the return to manual (see "Automatic recordings" below). A recording started or stopped by hand from the Edging menu is left alone. |
| `record_knob_marks` | false | While a recording is running, a click of the knob on the main screen writes a mark into it (see below) instead of opening the main menu. Holding the knob for half a second opens the main menu. Without a recording, a click opens the menu as usual. |
| `time_zone` | `UTC0` | The time zone of recording names, as a POSIX TZ string (see "Recording names" below). Not in the menu: `config.json`, `configSet` or the WebSocket `setTime`. |

A recording holds up to 15 seconds of readings in memory between writes to the card.

### Recording names

A recording is named by the local time it starts: `log-YYYYMMDD-HHMMSS.csv`. The device's clock
is set from the internet (SNTP) once Wi-Fi is connected, or by an app with the WebSocket `setTime`
command if the network has no internet. Until then the clock reads 1970, and a recording is named
`log-boot<N>-<SSSSSS>.csv` instead: `N` counts the device's starts, `SSSSSS` is the seconds since
this start (`log-boot12-000345.csv`). If a name is already on the card, `-1` to `-9` is added
(`log-20261204-184909-1.csv`), so a recording never replaces another.

`time_zone` is a POSIX TZ string: the standard zone's name and its offset **west** of UTC, then
optionally the summer-time name and the rules for when it starts and ends. Examples:

| Where | `time_zone` |
|---|---|
| UTC (the default) | `UTC0` |
| US Pacific | `PST8PDT,M3.2.0,M11.1.0` |
| US Eastern | `EST5EDT,M3.2.0,M11.1.0` |
| UK | `GMT0BST,M3.5.0/1,M10.5.0` |
| Central Europe | `CET-1CEST,M3.5.0,M10.5.0/3` |
| India | `IST-5:30` |
| Sydney | `AEST-10AEDT,M10.1.0,M4.1.0/3` |

Names are 3 to 10 letters, or 3 to 10 letters, digits, `+` and `-` in `<...>` (`<+0530>-5:30`).
Offsets are `[+-]hh[:mm[:ss]]`, hours up to 24; a rule's time after `/` has no sign, hours up
to 167. At most 63 characters. A `configSet` or `setTime` with anything else is refused; in
`config.json` or from the console it is replaced by `UTC0`, with a warning in the serial log.

### Automatic recordings

With `record_auto_sessions` on:

- A recording starts when you switch from manual to automatic, if none is running. A switch to
  plugin control in between keeps it running; plugin control alone never starts one.
- When you return to manual it **keeps running for three minutes** and then ends by itself, so
  that what follows the stop is in the file too (an orgasm can last about two minutes). If you
  switch back to automatic within those three minutes, the same recording continues, and the
  next return to manual gets three minutes again. Plugin control during the three minutes
  neither ends nor extends it.
- "Stop Recording" in the Edging menu ends it at once, at any time.
- It starts and ends without a message; the record icon in the status bar shows it. A message
  appears only if something fails (no card, write error).
- Before switching the device off, wait for the record icon to go out or use "Stop Recording":
  up to 15 seconds of readings are still in memory.

A recording has one row per control step (about 35 a second). Its last column, `events`, names
what happened in that step, joined with `|`: `edge`, `orgasm`, `denial`, `permit`, `mode_manual`,
`mode_auto`, `mode_plugin`, and the marks `mark1` to `mark9`.

### Marks

A mark is a note in the recording that says "this moment matters". There are two ways to set one:

- **The knob**, with `record_knob_marks` on (Edging menu: "Knob Marks"): each click writes
  `mark1`. The mark lands when the knob is released, in the next control step. The knob LED goes
  white for a moment (not in plugin control). Clicks are not counted on the device: if you use two
  or three clicks to mean different things, count them afterwards from the rows. A message on
  screen takes the click first, as it does for every button, and no mark is written; so does the
  control lock.
- **The WebSocket `mark` command** ([WebSocket.md](WebSocket.md)), with a number from 1 to 9.

A recording that `record_auto_sessions` starts shows no "Recording started" message, so the first
click of a session is a mark and not the dismissal of that message.

## Settings that need a restart

Every setting above applies at once. The settings below are read only when the device starts (the
network ones also when Wi-Fi connects). A change from `configSet`, the console's `config set` or a
plugin is stored and saved, but does nothing until the device restarts. `configSchema` marks them
`"restart": true`, `configSet` replies with `restartNeeded` and `restartKeys`, `config set` prints
"A restart will be required", and a plugin's `set_system_config` returns 1.

| Setting | Needs restart | Also applied by |
|---|---|---|
| `wifi_on` | yes | the Networking menu's Wi-Fi switch |
| `wifi_ssid`, `wifi_key`, `hostname`, `mdns_enabled`, `websocket_port`, `use_ssl`, `ssl_cacert_path`, `ssl_prvtkey_path` | yes | a Wi-Fi reconnect from the Networking menu |
| `bt_on` | yes | the Networking menu's Bluetooth switch |
| `bt_display_name` | yes | (the mDNS instance name also on a Wi-Fi reconnect) |
| `led_brightness` | yes | the UI Settings menu |
| `language_file_name` | yes | the language menu. Clearing it back to English applies at once |

`bt_on` turned on while Wi-Fi is on is put back to off unless `force_bt_coex` is set; that is no
change, so no restart is asked for. `store_command_history` and `console_basic_mode` are read when
the serial console starts, which this firmware does not do, so they have no effect either way.

## Remote Console

| Setting | Default | Meaning |
|---|---|---|
| `remote_console_enabled` | false | Lets a program on your network run a few read-only console commands over the WebSocket (`serialCmd`): list the SD card, read text files on it, show the settings, tasks and memory. Networking menu: "Remote Console". |

It is off unless you turn it on, and it can only be changed **at the device**:

- in the menu: Networking > Remote Console; or
- in `config.json` on the SD card, read when the device starts:

```json
{
    "remote_console_enabled": true
}
```

  Add the line to the file you have (the other keys stay; mind the comma between entries). A
  file without the key means off. Set it to `false`, or remove the line, to turn it off again.

It cannot be changed over the WebSocket (`configSet` refuses it) or by a plugin: otherwise
anyone on your network could turn it on and the switch would protect nothing. Without an SD
card the menu changes it until the device is switched off.

What it allows, and what it does not:

- Only reading. No command that is reachable changes a setting, a file or the device; the
  commands that do, and the I2C commands, are refused. The full list is in
  [WebSocket.md](WebSocket.md), `serialCmd`.
- The WebSocket has no password, so while it is on, **anyone on your network can read the text
  files on the SD card** (32 KB or smaller): plugin files, notes, old copies of `config.json`.
- The Wi-Fi password is never sent: it shows as `********`, also inside a file. A file with a
  private key in it (the HTTPS server's key) and files that are not text are not sent at all.
- Recordings are too large for it; download those with `tools/recording_download.py`.

Leave it off when you do not need it.

## Updates

| Setting | Default | Meaning |
|---|---|---|
| `remote_update_url` | stable channel | Where "Check for Updates" looks. Test builds: add `/test` (see README, "Update channels and test builds"). |
