# Edge-o-Matic 3000: what this firmware adds

This is a companion to Maus-Tec's user guide
([Edge-o-Matic_UserGuide.pdf](Edge-o-Matic_UserGuide.pdf)), which still covers setting up and
using the device. This page covers only what this community firmware adds or changes, and how to
use it. Every setting is described in more detail in [Configuration.md](Configuration.md).

## Finding your way around

On the main screen (the one with the arousal bar):

- **Click the knob** to open the **Main Menu** (Edging Settings, Orgasm Settings, Networking,
  Update and more).
- **Left button (MENU)** opens the **Edging Menu** (recording and the denial count).
- **Middle button (STOP)** stops the motor and switches to manual.
- **Right button (AUTO / MANUAL)** switches between automatic edging and manual control.
- **Turning the knob** sets the motor speed in manual mode, and the Arousal Limit in automatic
  mode.

In a menu, BACK goes up one level.

## Updates

Main Menu > Update > **Check for Updates**

The device looks for a newer version online (Wi-Fi must be connected) and for firmware files
(`.bin`) at the top of the SD card. Each one it finds is listed: "Update via Internet" or
"SD: *version*". Choose one to install. The device restarts by itself when the install is done.
If nothing is found you see "No updates found."

Before it checks, the device stops the motor, switches to manual, disconnects any Bluetooth
accessories (see [Bluetooth accessories](#bluetooth-accessories)), saves and ends any running
recording, and pauses Bluetooth. Bluetooth starts again when you leave the Update menu.

If an install fails you see "Failed: ..." and can retry, or press BACK to carry on with the
version you have.

### Automatic rollback

After a new version starts for the first time, **leave the device on for 30 seconds**. Once it
has run normally for 30 seconds it keeps the new version. If it is switched off, or crashes and
restarts, before then, it goes back to the version it had before. You can then simply install the
update again.

### Update channels: joining or leaving the test channel

There are two channels:

- **Stable** (the default): releases only.
- **Test**: every test build, and each release. Test builds are for trying out new features
  before a release; they may have problems.

The channel is the `remote_update_url` setting. There is no menu item for it. To change it, edit
`config.json` on the SD card and restart the device (or send it with the WebSocket `configSet`
command):

- Join the test channel:
  `"remote_update_url": "https://xboarder56.github.io/edge-o-matic-3000/test"`
- Go back to stable:
  `"remote_update_url": "https://xboarder56.github.io/edge-o-matic-3000"`, or remove the line.

Then use Check for Updates as usual. A device that is running a test build is not offered an
older stable release after going back to the stable channel; it is offered the next release when
it comes out. Channels only move forward: you will not be offered a version older than the one
you have.

## Edging Settings

Main Menu > Edging Settings

### Arousal Limit

Main Menu > Edging Settings > **Arousal Limit**

The arousal level at which the motor stops (a denial). Lower stops sooner. The menu goes up to
2048; a value below 10 works as 10. In automatic mode you can also turn the knob on the main
screen to change it, from 10 to 2048. A higher value set in `config.json` (up to 65535) is not
raised further by the knob, and stays as it is until you turn the knob down.

### Calibrate Limit

Main Menu > Edging Settings > **Calibrate Limit** (just below Arousal Limit)

How big a squeeze looks to the device depends on you, the plug, how far it is inflated and the
sensor sensitivity. Calibrate Limit measures your resting pressure and three squeezes and
suggests an Arousal Limit. **Nothing changes unless you press APPLY at the end.**

Before you start: be in manual mode with the motor off (pressing STOP on the main screen does
both), and wear the plug as you would in a session. Otherwise you see "Switch to manual first."
or "Turn the motor off first."

BACK leaves at any step and changes nothing. The screens are:

1. **Start.** Explains what will happen. Press START.
2. **1/3 Rest.** Stay relaxed for 8 seconds while a bar fills.
3. **2/3 Squeeze 1 of 3** (then 2 and 3). Squeeze firmly, then let go. "Rise" shows how big the
   squeeze is right now and how big it needs to be to count. Each squeeze must come within
   15 seconds.
4. **3/3 Motor check** (optional). RUN turns the motor on for 3 seconds at your Motor Max Speed
   to see how much it disturbs the sensor; SKIP leaves it out. While the motor runs, **any
   button stops it**, even when a message is showing on the screen. The motor never starts
   unless you press RUN.
5. **Result.** Turn the knob to see the whole list. "Suggested limit" is the new value and
   "Limit now" is the current one. **APPLY** sets and saves the suggested limit, and takes you
   back to Edging Settings with the message "Arousal Limit set to *N*." BACK keeps your current
   limit.

Warnings that may appear on the result screen:

- "! Sensor near its top": your squeezes nearly reach the top of the sensor's range. Let a little
  air out of the plug, or lower Sensor Sensitivity.
- "! Noise high for limit": the sensor reading is unsteady compared with the suggested limit, so
  small movements could add arousal.
- "! Detector not idle": the orgasm detector did not settle while you were at rest (see
  [Auto Re-zero](#auto-re-zero)).

If something goes wrong (no squeeze within 15 seconds, a squeeze not let go, the mode changed),
the screen says "Calibration stopped.", why, and "Nothing was changed."

The suggestion is a starting point, not a measurement of your edge. Adjust from there with the
knob. The squeezes during calibration are real squeezes to the rest of the device: arousal rises
and plugins see them.

### Early Stop

Main Menu > Edging Settings > **Early Stop** (off by default)

Normally a squeeze is counted when it peaks and the pressure starts to fall, so the motor stops
at the top of the squeeze that crosses the limit. With Early Stop on, the motor stops as soon as
the squeeze in progress would take arousal over the limit, a fraction of a second sooner. Expect
stops to come sooner and possibly a few more denials (for squeezes that would only just have been
let through). It has not yet been tried on a person; see [Configuration.md](Configuration.md#early-stop-arousal_early_stop).

## Orgasm Settings

Main Menu > Orgasm Settings

### How orgasm detection works

**The idea.** The detector watches the pressure for an actual orgasm. It first waits for a
**clench**: the pressure rises a set amount above your resting pressure (Sustained Threshold),
once arousal is high enough (Arousal Gate). From there, one of two rules reports an orgasm:

- **The rhythm rule:** a series of contractions, evenly spaced (Rhythm Interval Min to Max apart,
  no more uneven than Rhythm Variance). After Rhythmic Min Peaks of them, it reports an orgasm.
- **The long-clench rule (Sustained Fallback):** the clench has lasted Sustained Fallback (5 s)
  without letting go for longer than Sustained Dropout.

An optional third rule, the **relaxation rule** (Relax Gate, off by default, for testing), makes
the rhythm rule stricter: a contraction counts only if the pressure came back down near your
resting pressure since the one before. A held clench with small wobbles then no longer passes as
a rhythm; a real series of contractions, which relax in between, still does.

After a report the detector waits until the pressure has been back near rest for Recovery Time,
then watches again.

**What it does not do.** It does **not** decide when the motor stops for a denial. That is arousal
against the Arousal Limit (Edging Settings), and it works the same whether the detector sees
anything or not.

**What it does affect:**

- **Reports.** "Edge" when a clench starts and "orgasm" when one is detected: in the `events`
  column of recordings, to plugins (`edge_start`, `orgasm_start`), and to WebSocket apps. Plugins
  can act on them, for example to change what happens after an orgasm; the firmware itself does
  nothing more. With Detection Armed off nothing is reported, but the detector's columns are
  still recorded.
- **Clench Arousal Boost**, if you turn it on: while the detector sees a clench (or a rhythm
  starting), arousal goes up faster, so a clench brings the stop sooner. This is the only way the
  detector can affect the motor.

**The settings**, Main Menu > Orgasm Settings, in the order you would look at them:

| Menu item | Config key | Default | What it does | When to change it |
|---|---|---|---|---|
| ***Start here*** | | | | |
| Detection Armed | `od_detection_armed` | On | Send the edge and orgasm reports. | Off to only record what the detector does, without plugins or apps reacting. |
| Detection Mode | `od_mode` | Auto | Auto uses both rules; Rhythmic Only and Sustained Only use one. | Sustained Only if your contractions are never regular; Rhythmic Only if long holds give false reports. |
| Arousal Gate | `od_arousal_gate_percent` | 70 % | Watch for a clench only once arousal is this share of the Arousal Limit (half of it for the rhythm rule's report). | Lower if real orgasms come at low arousal; 0 to always watch. |
| Sustained Threshold | `od_sustained_threshold` | 200 | How far above rest the pressure must rise to count as a clench. | Higher if ordinary squeezes start a clench; lower if your clenches are weak. |
| ***Rhythm rule*** | | | | |
| Peak Min Amplitude | `od_peak_min_amplitude` | 40 | The smallest rise that counts as one contraction. | Lower if contractions are missed; higher if noise counts. |
| Rhythmic Min Peaks | `od_rhythmic_min_peaks` | 4 | Contractions in a regular series before an orgasm is reported. | Higher for fewer false reports, at the cost of a later report. |
| Rhythm Interval Min | `od_rhythmic_interval_min_ms` | 500 ms | The shortest time between two contractions. | Rarely. |
| Rhythm Interval Max | `od_rhythmic_interval_max_ms` | 1200 ms | The longest time between two contractions. | Higher if your contractions are slower (see the example below). |
| Rhythm Variance | `od_rhythmic_interval_variance_ms` | 200 ms | How uneven the spacing may be (standard deviation). | Higher if your rhythm is less regular. |
| Rhythm Timeout | `od_rhythmic_timeout_ms` | 1500 ms | No contraction for this long: the series is over. | Higher together with Rhythm Interval Max. |
| Relax Gate | `od_relax_gate` | Off | The relaxation rule: a contraction counts only after the pressure came back near rest. | On to test it if long holds are reported as rhythm. |
| Relax Gate Level | `od_relax_gate_counts` | 50 | How near rest the pressure must come, above your resting pressure. | Lower is stricter. |
| ***Long-clench rule*** | | | | |
| Sustained Fallback | `od_sustained_fallback_ms` | 5000 ms | A clench this long is reported as an orgasm. | Higher if long deliberate holds are reported. |
| Sustained Dropout | `od_sustained_dropout_ms` | 500 ms | How long the pressure may dip during the clench without it starting again. | Up to about 1000 ms; see below. |
| ***Advanced*** | | | | |
| Recovery Time | `od_recovery_ms` | 3000 ms | Time back near rest after a report before watching again. | Rarely. |
| Auto Re-zero | `od_auto_rezero_ms` | Off | Take a new, steady resting pressure as rest, so the detector cannot get stuck. | 2 min if the resting pressure drifts up during a session; see below. |
| Clench Arousal Boost | `od_clench_arousal_boost` | Off | Add to arousal while a clench is seen. | On if clenching should bring the stop sooner. |
| Boost Amount | `od_clench_arousal_boost_amount` | 5 | How much is added each control step (about 35 a second). | With Boost on, to taste. |
| Arousal Decay Rate | `arousal_decay_rate` | 60 | Not a detector setting: how slowly arousal fades (see [Configuration.md](Configuration.md)). | It changes edging, not detection: rarely. |

Every key, with its range, is also in [Configuration.md](Configuration.md), "Orgasm detector".

> **An example tuned from one real recording**
>
> - Rhythm Interval Max **2000 ms**: the contractions that were reported came 1.0 to 1.6 s apart;
>   the default stops counting at 1.2 s.
> - Rhythm Variance **350 ms**: their spacing varied by about 240 ms (standard deviation), more than
>   the default allows; a held clench in the same recording varied by about 440 ms.
> - Sustained Fallback **8000 ms**: a deliberate hold of a few seconds in that recording no
>   longer counted as an orgasm; the real one was reported by its rhythm.
> - Clench Arousal Boost **on**, Boost Amount **5**: a clench brings the stop a little sooner.
>
> The trade-off: an orgasm less regular than that one may be reported late or not at all, and
> deliberate rhythmic squeezing still counts as a rhythm. Start from the defaults and change one
> thing at a time.

**How to check it.** Make a recording (see [Recording](#recording)) and look at the columns
`detect_state` (0 resting, 1 clench, 2 rhythm, 3 orgasm reported), `detect_mode_used` (`R` rhythm
or `S` clench, for the last report), `baseline` (the resting pressure), `sustained_ms`,
`peak_count` and `last_interval_ms` (the time between the last two contractions), and the `edge`
and `orgasm` events. A WebSocket app sees the same live in each reading: `detectState` (`IDLE`,
`SUSTAINED`, `RHYTHMIC`, `DETECTED`), `detectBaseline`, `detectPeakCount`, `detectSustainedMs`,
`detectLastIntervalMs` and `detectMode`.

### Auto Re-zero

Main Menu > Orgasm Settings > **Auto Re-zero** (after Recovery Time). Choices: Off (default),
1 min, 2 min, 5 min.

The detector measures clenches against your resting pressure. If your resting pressure rises and
stays up (the plug re-inflated, a change of position), every later reading looks like a clench:
the detector reports an orgasm and then gets stuck, reporting nothing more for the rest of the
session. With Auto Re-zero set, once the new level has lasted that long and has been steady for
10 seconds, the detector takes it as the new resting pressure and starts watching again. 2 min is
a good value.

It does not affect the motor or edging. Side effect: a very long orgasm whose contractions pause
for about 10 seconds and then resume may be reported twice; a longer time makes that less likely.
If a value that is not one of the choices was set in `config.json`, the list shows an extra row,
"Keep ...", and the value only changes if you pick another row.

### Sustained Dropout

Main Menu > Orgasm Settings > **Sustained Dropout** (default 500 ms)

A clench that lasts 5 seconds (Sustained Fallback) counts as an orgasm. Sustained Dropout is how
long the pressure may dip during that time without the count starting again.

**Keep it at about 1000 ms or less.** Above that, the gaps between separate squeezes are bridged
too: steady, deliberate squeezing (about one squeeze a second) then counts as one long clench, and
after 5 seconds the detector reports an orgasm that did not happen. This matters if a plugin acts
on orgasm reports, or if Clench Arousal Boost is on.

### Clench Arousal Boost

Main Menu > Orgasm Settings > **Clench Arousal Boost** (off by default) and **Boost Amount**
(0-50, default 5)

While the detector sees a clench, add to arousal, so a clench brings the stop sooner. Boost Amount
is how much is added each control step (about 35 times a second).

## Recording

Recordings are CSV files written to the SD card. They are useful for looking at a session
afterwards, or for tuning your settings.

### Start and stop by hand

Left button (MENU) on the main screen > Edging Menu > **Start Recording** / **Stop Recording**

The menu shows whichever applies. Starting shows "Recording started:" and the file name;
stopping shows "Recording stopped."

### Auto CSV Record

Edging Menu > **Auto CSV Record** (off by default)

With it on, a recording starts each time you switch from manual to automatic, and ends
**three minutes after you return to manual**, so that what happens after the session (an orgasm
can last a couple of minutes) is in the file too. If you go back to automatic within those three
minutes, the same recording carries on. A recording you started yourself is left alone, and
"Stop Recording" ends an automatic one at once.

An automatic recording starts and ends without a message; watch for the **record icon** in the
status bar at the top of the screen. A message appears only if something goes wrong (no card, a
write error).

### Knob Marks

Edging Menu > **Knob Marks** (off by default)

With it on, while a recording is running, **a click of the knob on the main screen writes a
mark** into the recording instead of opening the Main Menu. The knob light flashes white briefly
to confirm (not in plugin control). **Hold the knob for half a second** to open the Main Menu.
When no recording is running, a click opens the Main Menu as usual.

Every click writes the same mark; the device does not count clicks. If you want marks to mean
different things, use a number of quick clicks and count them in the file afterwards. A
suggestion:

| Clicks | Meaning |
|---|---|
| 1 | close |
| 2 | late |
| 3 | false |

If a message is on screen, the first click only closes the message and no mark is written.

### The record icon, files and columns

- The **record icon** in the status bar shows while any recording is running.
- Files go in the top folder of the SD card, named by the date and time they started, as the
  device's clock has it: `log-YYYYMMDD-HHMMSS.csv`. The clock is set from the internet once
  Wi-Fi connects (or by an app); it is UTC unless you set `time_zone` (see
  [Configuration.md](Configuration.md), "Recording names"). Before the clock is set, a file is
  named `log-boot<N>-<seconds>.csv`: the device's start number and the seconds since that start.
- The device keeps up to 15 seconds of readings in memory between writes to the card. **Before
  switching off**, wait for the record icon to go out, or use Stop Recording.

Each row is one control step (about 35 a second). The columns, in short:

- `millis`: time in milliseconds.
- `pressure`, `avg_pressure`: the sensor reading and its average.
- `arousal`, `motor_speed`, `sensitivity_threshold`: arousal, the motor speed and the Arousal
  Limit.
- `detect_state` through `last_interval_ms`: what the orgasm detector is doing.
- `events`: what happened in that step, such as `edge`, `orgasm`, `denial`, `permit`,
  `mode_manual`, `mode_auto`, `mode_plugin`, and marks (`mark1` for a knob click).

## Bluetooth accessories

### Pairing

1. Main Menu > Networking > **Enable Bluetooth**: on. While Enable WiFi is on, Enable Bluetooth
   cannot be changed (and the other way round): turn Wi-Fi off first.
2. Main Menu > Networking > **Scan for Devices** > **Start Scan...**
3. Choose your accessory from the list. "Connected!" means it is ready.

Only accessories that one of your installed plugins can drive appear in the list.

**Two accessories at once:** pair the second one the same way. Pairing a second accessory no
longer disconnects the first.

To disconnect one: Main Menu > Networking > **Connected Accessories**, choose it (DISC).

### Turning Bluetooth off, and Check for Updates

Turning Bluetooth off (Networking > Enable Bluetooth) and Check for Updates both **disconnect
your accessories first**. You see "Disconnecting accessories..." for a moment. Losing the
connection is what stops an accessory that runs patterns on its own. If accessories are
connected, the motor stops and the device switches to manual first, because edging pauses while
it waits.

If an accessory will not disconnect, you see **"Couldn't disconnect accessories. Try again."**
Bluetooth stays on (or the update does not start). Try again; if it keeps happening, switch the
accessory off and retry.

## The stop button and the controls lock

**The middle button (STOP) on the main screen always stops the motor**, even while a message is
showing. Other buttons only close the message.

**Controls lock.** A plugin (such as smart-lock) or a WebSocket app can lock the device's
controls. While locked, **all buttons and the knob are ignored, including STOP**. The screen does
not show the lock, so if nothing responds, the controls may be locked. To unlock, **hold the left
button (MENU on the main screen, BACK in menus) and the right button together for 5 seconds**.
This always works, whatever locked the device. Switching the device off and on also clears the
lock.

## A plugin that stops the device from starting

If the device crashes while it loads a plugin at start-up, it turns that plugin off at the next
start and shows "Boot failed in plugin:" with the plugin's file. The file on the SD card is
renamed from `.json` to `.off`; nothing is deleted. It does the same if the device is switched off
**twice in a row** while loading the same plugin (a plugin that hangs while loading). To have the
plugin back, install it again or rename the file back. Only loading is watched: a plugin that
crashes later, while it runs, is not turned off. Details: [WebSocket.md](WebSocket.md),
`pluginList`.

## Apps and the WebSocket API

The device has its own control page: open `http://<device address>/` (for example
`http://eom3k.local/`) in a browser on the same network. It shows the live readings, sets the
mode, the motor and every setting, starts recordings and downloads them, installs plugins, and has
a STOP button on every page. No password: anyone on your network can open it. See
[WebUI.md](WebUI.md).

**STOP on the page (or an app's `stop` command)** switches to manual mode, turns the motor off and
**holds it off**: plugins cannot start the motor again until you do something yourself (press a
button other than STOP or turn the knob on the device, choose Automatic, or set a speed). The
device's own STOP button stops the motor but does not start a hold, nor end one. A recording keeps running. The hold is not saved:
after a restart the device starts in manual mode with the motor off anyway.

If you use an app or script that talks to the device over Wi-Fi, the commands and events it can
use are in [WebSocket.md](WebSocket.md).

### Remote Console

**Networking > Remote Console** (off by default) lets a program on your network run a few
read-only console commands over the WebSocket: list the SD card, read small text files on it,
show the settings, tasks and memory. It can't change anything. Writing files, changing settings,
restarting and the internal I2C commands are all refused.

- It can only be turned on **at the device**: in this menu, or with `"remote_console_enabled": true`
  in `config.json` on the SD card. An app can't turn it on, and neither can a plugin.
- While it is on, **anyone on your network can read the text files on the SD card** (32 KB or
  smaller), because the WebSocket has no password. The Wi-Fi password is always hidden, and the
  HTTPS key file and non-text files are never sent.
- Leave it off unless you need it. Details: [Configuration.md](Configuration.md), "Remote Console".

## Settings only in config.json

Some settings have no menu item. Change them in `config.json` on the SD card (then restart), or
with the WebSocket `configSet` command. Each is described in [Configuration.md](Configuration.md):

- `time_zone`: the time zone of recording names, such as `PST8PDT,M3.2.0,M11.1.0`.
- `remote_update_url`: the update channel (see [Updates](#update-channels-joining-or-leaving-the-test-channel)).
- `calibrate_limit_percent`: how high Calibrate Limit sets the suggestion, as a percentage of
  your squeeze (default 100).
- `arousal_peak_min_amplitude`: the smallest squeeze that adds to arousal.
- `arousal_drift_follow_s`: ignore a slow upward drift of the resting pressure.
- `arousal_decay_mode`: how arousal fades.
- `pressure_smoothing`, `use_average_values`: averaging of the pressure reading.
- `update_frequency_hz`: how often the control step runs.
- `od_auto_rezero_before_orgasm`: let Auto Re-zero act before an orgasm has been reported.
