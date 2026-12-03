# Configuration

Settings live in `config.json` at the root of the SD card. [`examples/config.json`](../examples/config.json)
lists every setting at its firmware default (Wi-Fi name and password are placeholders). You only
need the keys you want to change: missing keys keep their default, and out-of-range values are
clamped with a warning in the serial log.

Ways to change a setting:

- the on-device settings menu (the common ones; the help text there matches this page);
- the WebSocket `configSet` command ([WebSocket.md](WebSocket.md)), which saves to the SD card;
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
| `sensitivity_threshold` | 600 | The Arousal Limit: arousal at which the motor stops. Lower stops sooner. |
| `motor_min_speed`, `motor_max_speed` | 10, 128 | Speed range of the automatic ramp (0-255). |
| `motor_ramp_time_s` | 30 | See the timing table. |
| `cooldown_delay_ms` | 1000 | Pause after a denial before the motor restarts. |
| `cooldown_random_ms` | 1000 | Up to this much random time added to each cooldown. 0 for none. |
| `arousal_holdoff_ms` | 1000 | After the motor restarts, arousal is not checked against the limit for this long. |
| `vibration_mode` | 1 | 1 Ramp/Stop (ramp up, stop at the limit), 2 Depletion, 3 Enhancement, 4 Pattern. |
| `pressure_smoothing` | 5 | Number of readings averaged. |
| `use_average_values` | false | Use the averaged pressure for arousal (smoother, slower). |
| `arousal_decay_rate`, `arousal_decay_mode` | 60, 0 | See the timing table. |
| `arousal_peak_gate` | 0 | Optional. Smallest squeeze height that adds to arousal. 0: one tenth of the Arousal Limit, as always. |
| `arousal_trough_relax_s` | 0 | Optional. The low point squeezes are measured from slowly follows the pressure upward over this many seconds, so a slow drift (a plug settling) is not counted as a squeeze. 0 off; otherwise 5 or more. |

## Orgasm detector

| Setting | Default | Meaning |
|---|---|---|
| `od_detection_armed` | true | Send detector events. Off: log only. |
| `od_mode` | 0 | 0 Auto (rhythmic first, then sustained), 1 rhythmic only, 2 sustained only. |
| `od_arousal_gate_percent` | 70 | Detection only arms once arousal is at least this percentage of the Arousal Limit. 0 for always. |
| `od_sustained_threshold` | 200 | Pressure above the resting baseline that counts as a clench. |
| `od_sustained_fallback_ms` | 5000 | A clench this long counts as an orgasm (sustained path). |
| `od_sustained_dropout_ms` | 500 | Pressure below the threshold this long resets to idle. |
| `od_peak_min_amplitude` | 40 | Smallest contraction counted on the rhythmic path. |
| `od_rhythmic_min_peaks` | 4 | Contractions in a regular series before it counts (1-8). |
| `od_rhythmic_interval_min_ms`, `_max_ms` | 500, 1200 | Allowed time between contractions. |
| `od_rhythmic_interval_variance_ms` | 200 | How regular the series must be. |
| `od_rhythmic_timeout_ms` | 1500 | No contraction for this long: back to the sustained path. |
| `od_recovery_ms` | 3000 | Time back at the baseline after a detection before the detector is idle again. |
| `od_rebaseline_ms` | 0 | Latch release, see below. 0 off; otherwise 30000 or more. |
| `od_rebaseline_all_states` | false | Apply the latch release before a detection too. |
| `od_clench_arousal_boost` | false | While a clench is detected, add to arousal (so a clench brings the stop sooner). This is the only way the detector affects the motor. |
| `od_clench_arousal_boost_amount` | 5 | See the timing table. |

### The detector latch and `od_rebaseline_ms`

The detector compares the pressure with a resting **baseline**. Once it has left idle, the baseline
can only move down. If the resting pressure then rises and stays up (the plug re-inflated, a change
of posture, the plug settling), every reading looks like a clench: the detector stays in its
detected state for the rest of the session and sends no more events. That is the latch. It does
not affect arousal or the motor (unless `od_clench_arousal_boost` is on); it silences the
detector's events and log entries.

With `od_rebaseline_ms` set (120000, two minutes, is a sensible value), once the pressure has stayed
away from the baseline that long **and** has been steady for 10 seconds (or `od_recovery_ms` plus
1 second, if longer), the detector takes the current resting pressure as its new baseline and
returns to idle.

Side effect when on: if a single orgasm lasts longer than that time, and its contractions pause
for about 10 seconds and then resume, the detector reports them as a new event (extra
`EVT_EDGE_START`, possibly a second `EVT_ORGASM_START`). A longer value makes that less likely.
Leave it off if a plugin relies on exactly one orgasm event per orgasm.

## Updates

| Setting | Default | Meaning |
|---|---|---|
| `remote_update_url` | stable channel | Where "Check for Updates" looks. Test builds: add `/test` (see README, "Update channels and test builds"). |
