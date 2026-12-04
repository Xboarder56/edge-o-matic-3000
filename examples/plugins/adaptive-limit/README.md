# Adaptive Limit (example plugin)

An example of a plugin that changes the arousal limit during a session. It is **not installed by
the firmware and not part of any release**: it is here to read, copy and change. As shipped it is
switched off (`enabled` is false) until you turn it on in its settings.

## What it does

- A denial that comes within **Quick Edge Secs** of the denial before means the edges are coming
  fast. The limit is lowered by **Step %** of your Arousal Limit, so the next stop comes sooner.
- When **Give Back Secs** pass without a denial, one step is given back, and so on until the limit
  is your own again.
- In total it never lowers by more than **Max Lower %**, and it never raises the limit above your
  own.
- The change is made with `set_arousal_threshold_offset`: it holds for the session only and is
  never saved. Your Arousal Limit setting is not touched. The firmware clears the change when the
  device goes back to manual mode.

| Setting | Key | Default | Range |
|---|---|---|---|
| Enable Adaptive Limit | `enabled` | off | |
| Step % | `step_pct` | 2 | 1-10 |
| Max Lower % | `max_pct` | 10 | 1-50 |
| Quick Edge Secs | `quick_s` | 20 | 5-120 |
| Give Back Secs | `calm_s` | 60 | 10-600 |
| Show Messages | `show_toasts` | off | |

Times are counted in whole seconds, so a window is right to about one second.

## Before you turn it on: set a Limit Floor

Set **Edging Settings > Limit Floor** on the device (`arousal_limit_floor_percent`, see
[doc/Configuration.md](../../../doc/Configuration.md)) to 100 minus **Max Lower %**: 90 % with
the defaults. The floor is kept by
the firmware, whatever this or any other plugin asks for: the limit in use never goes below that
share of your Arousal Limit. **Max Lower %** is only this plugin's own bound.

That matters for a rule like this one, because it feeds itself: a lower limit makes the next stop
come sooner, which counts as another quick edge. With a wide bound the motor can end up hardly
running. That is why the steps are small and the default bound is 10 %. If the motor hardly runs,
lower **Max Lower %**, raise the Limit Floor or turn the plugin off.

Keep **Max Lower %** at 10 or below unless you have set the floor. In a simulation with model persons
(assumptions, not measurements) a Max Lower of 25 left one model person's motor running a fifth of the
time, and even a floor of 80 % only partly helped. When edges come often (within **Quick Edge Secs** of
each other) the rule sits at its bound most of the session, so it then acts much like an Arousal Limit
set **Max Lower %** lower; in the simulation its gain over such a fixed setting was within noise.

## What has been checked, and what has not

- The plugin's own tests (`plugin.test.mtp`, 11 tests) pass in the `mt-sdk` simulator.
- On a computer, with the firmware's plugin runtime (the real loader and interpreter), stand-ins
  for the four host functions it calls and the firmware's own limit calculation: 32 checks pass.
  They cover that nothing is called while it is off, the step and the bound, giving back, the end
  of a session, the Limit Floor holding against a 50 % request, eleven days of uptime and the clock
  wrapping round after 24.8 days.
- While nothing is lowered a tick makes no host call. While something is lowered it reads the
  Arousal Limit once a second.
- Memory, from a model of the device's heap: 7.7 KB once loaded, 36 KB while it loads.
- **It has not been run on a device or in a session.** Whether the rule feels right is not known,
  and it will differ from person to person. A study of a similar rule in a simulation helped some
  simulated persons and left one with the motor running a tenth of the time, which is what the
  bounds are for.

## Using it

Copy `plugin.json` to the SD card as `/plugins/adaptive-limit/plugin.json` and restart the device.
Set the Limit Floor, then enable the plugin in its settings.

## Changing it

`plugin.mtp` is the source and `plugin.json` is built from it with
[mt-sdk](https://github.com/MausTec/mt-sdk) (`mt-sdk build`, `mt-sdk test`). The `@platforms` line
points at the API description of an [eom-plugins](https://github.com/MausTec/eom-plugins) checkout
(`features/<name>/` next to `api/`); build it there, or change the path.

Two things about the plugin language that this source works around:

- Arithmetic is done in 32-bit floats. A number that does not fit an integer must not be stored in
  one, and a difference of two `millis()` values can be that after the clock wraps round. The
  plugin therefore counts in seconds.
- Inside a `def`, assign a global from a local variable, not from an expression.
