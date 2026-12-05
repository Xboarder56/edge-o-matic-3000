# WebSocket Communication

The Edge-o-Matic 3000 serves as a WebSocket host for streaming data over wireless networks. The NoGasm UI project makes 
use of this, but you are free to develop your own interface.

The WebSocket is at `/` on the device's web port. Since 2.1.1-dev.15 a plain browser request for
`/` (not a WebSocket upgrade) gets the device's own page ([WebUI.md](WebUI.md)), which uses this
API over the same address. WebSocket upgrades to `/` work as before.

The WebSocket interface uses JSON serialization for both sending and receiving packets. The structure of a payload sent 
TO the Edge-o-Matic is a key-value object with each key corresponding to a command, and a value corresponding to the 
arguments to that command. Responses streamed from the device should be handled similarly. 

**An example request sent to the WebSocket channel:**

```json
{
    "configSet": {
        "motor_max_speed": 255
    },
    "configList": {
        "nonce": 1234
    }
}
```
 
**The associated response:**

```json
{
    "configList": {
        "nonce": 1234,
        "_filename": "/config.json",
        "motor_max_speed": 255,
        …
    }
}
```

Multiple commands can be sent in either direction, but only one of each command type can be specified. It is recommended
that you send only one command per request. To track responses to commands, you can use the “nonce” parameter, which 
some commands support. This is a numeric identifier that is returned with the associated response and can be used to 
filter duplicate responses.

**Replies.** Every command's reply comes back under the command's name. A `nonce` is returned
only when the command's value is an object that has one (`"getState": {"nonce": 7}`; a bare value
such as `"setMotor": 128` cannot carry one). A command whose reply would be empty (for example a
`configSet` that worked, sent without a `nonce`) sends no reply at all. A failed command's reply
has `error` and/or `errno` and `code` (below).

### Compatibility, errors and limits

The API only grows: commands, fields and events are never removed or renamed, and a field never
changes type. New behavior is opt-in, so existing clients keep working. The exceptions, in
2.1.1-dev.15: `configLoad`, which never did anything, was removed (now `unknown_command`), and
`restart` now replies and is refused during a session (see each); the `sdStatus` message, never
sent, is no longer documented. `info` reports what a
build supports (since 2.1.1):

```json
"info": {
    "device": "Edge-o-Matic 3000", "serial": "…", "hwVersion": "2.4.1", "fwVersion": "2.1.1",
    "apiLevel": 1,
    "features": ["readingsHz", "errorCodes", "getWiFiStatus", "getSDStatus", "getState", "streamEvents",
                 "recordingState", "mark", "calibration", "configSchema", "readingsFull", "denialReason",
                 "pluginInstall", "logGet", "serialCmd", "readingsDropped", "recordingControl",
                 "clientList", "pluginRemove", "setTime", "configSave",
                 "timeQuery", "restartReply", "configRestart", "stop"],
    "readingsMaxHz": 50,
    "maxFrame": 4096,
    "maxDepth": 8
}
```

`apiLevel` goes up by one with each set of additions (absent before 2.1.1).

**Errors.** A failed command keeps the existing `error` text and/or `errno` number and, since
2.1.1, adds a stable `code` string meant for programs: `unknown_command` (`"error": "NOT
IMPLEMENTED"`), `parse_error` (invalid JSON, top level), `busy` (firmware update in progress;
never for `stop`),
`invalid_argument` (`errno` 1), `failed` (`errno` -1), `not_found` (`errno` 255),
`subcommand_not_found` (253), `subcommand_required` (254), `frame_too_large`,
`nesting_too_deep`, `no_memory` (the device ran short of memory; see **Memory** below).
Commands add codes of their own, listed with each command. The control lock (`setLock`) locks
only the device's buttons and knob: no command is refused because of it.

**Frame size.** Inbound frames larger than `maxFrame` bytes (4096) are answered with
`{"error": "Frame too large", "code": "frame_too_large"}` and the connection is closed. A full
`configSet` is about 1.5 KB.

**Nesting.** A message with more than `maxDepth` levels (8) of nested objects and arrays is
answered with `{"error": "JSON nested too deeply", "code": "nesting_too_deep"}` and is not
parsed; the connection stays open. Commands use two levels. Firmware that does not report
`maxDepth` has no such check: do not send it deeply nested messages.

**Memory.** When the device runs short of memory it answers `{"error": "Out of memory", "code":
"no_memory"}`, at the top level or under the command's name. This does not mean nothing ran:
a command is skipped only when the device cannot set up its reply before running it. If the
commands ran but the finished reply could not be built or printed, their results are lost and a
single top-level `no_memory` is sent instead. Before repeating a command that is not safe to run
twice, read the device's state (for example with `configList`).

A contract test (`tools/ws-stress/ws_contract.py`) checks every build against reply shapes recorded
from 2.1.0, so a change that would break an existing client fails the test.


## Server Commands

These commands are recognized by the WebSocket server running on the Edge-o-Matic 3000:
 

### `configSet`
Sets one or more configuration values.

**Arguments:**

|Argument|Type|Description|
|---|---|---|
|*|\<any>|Config keys / values|

**Example:**
```json
"configSet": { 
    "motor_max_speed": 255 
}
```

One setting cannot be changed this way: `remote_console_enabled`, the switch that lets
`serialCmd` run (since 2.1.1). It is changed only at the device, in its menu or in `config.json`
on the SD card; otherwise anyone on the network could turn it on, and it would protect nothing.
A `configSet` that would change it is refused as a whole, with `"code": "local_only"`, and none
of its other values are applied. Sending the value it already has (as `true` or `false`) is
accepted, so a client that sends back everything `configList` gave it keeps working.
`configSchema` marks such a setting with `"localOnly": true`.

A `time_zone` that is not a POSIX TZ string is refused the same way, with `"code":
"invalid_argument"` (since 2.1.1; see `setTime`). A value that is not an object is refused with
`invalid_argument`. Out-of-range numbers are corrected, not refused (see `configSchema`). A
`configSet` that worked replies only with its `nonce` (nothing without one); the settings are
saved to the card shortly after, and then every client subscribed with `streamReadings` gets a
`configList` message and every `streamEvents` subscriber a `config_changed` event. Since
2.1.1-dev.15 the save runs on a task of its own, so neither the reply nor the control loop waits
for the card (a save used to pause the control loop for about 100 ms); a burst of `configSet`s is
one save, and a change that comes in while a save runs is saved again after it.

**Settings that need a restart** (since 2.1.1-dev.15; `info.features` has `configRestart`). Most settings apply at once. The ones `configSchema`
marks `"restart": true` are read only when the device starts (Wi-Fi, Bluetooth, the server's port
and TLS, host name, mDNS, language file): they are stored and saved, but do nothing
until the device restarts. When such a setting now holds another value, the reply adds two members;
they are absent otherwise (sending the value it already has, or a value that is refused or put back,
adds nothing):

```json
"configSet": { "nonce": 7, "restartNeeded": true, "restartKeys": ["wifi_ssid", "hostname"] }
```

`restartKeys` lists the settings that changed, also one the device changed itself while checking
the values; it is left out if the device ran out of memory building it, `restartNeeded` is not.
Without a `nonce` a reply is sent only when it has these members. To apply them, send
[`restart`](#restart), which is refused while a session is running. The device menus apply the
Wi-Fi and Bluetooth switches and the language at once; a Wi-Fi reconnect from
the Networking menu also applies the network settings.
 

### `configList`
Requests all config values to be sent. The reply has `_filename` (the settings file on the card)
and every setting by its key, side by side (see `configList` under Server Responses).

**Example:**
```json
"configList": null
```


### `configSave`
Since 1.0.2; does something since 2.1.1-dev.15 (`info.features` has `configSave`; before that it
did nothing and replied only with the `nonce`). Writes the settings to their file on the SD card
now: the file they were loaded from (`_filename` in `configList`, normally `/config.json`). The
old file is kept as `config.json.bak`. `configSet` saves by itself a moment later, so this is only
needed by a client that wants to know the file is written. Takes any value (`{}`; an object may
carry a `nonce`); there is no path argument. Not refused during a session (`configSet` is not
either). No `configList` message or `config_changed` event follows: the settings did not change.

The reply has `saved: true` and `path`, the file on the card. Refused with `code` `no_sd` (no SD
card) or `save_failed` (the file could not be written; `error` says why). The reply waits up to 4
seconds for the card; a card slower than that gets `save_failed` with an `error` saying the save
goes on, and the file is then written when the card gets to it.

If the device loses power or restarts while it writes the file, it starts the next time with
`config.json.bak`, the settings before that save (since 2.1.1-dev.15; it shows "Settings restored
from config.json.bak."); a cut-short `config.json` is kept as `config.json.bad`.

```json
"configSave": {}
```
**Reply:**
```json
"configSave": {"saved": true, "path": "/config.json"}
```

`configLoad` (since 1.0.2, never did anything) was removed in 2.1.1-dev.15 and is now an unknown
command (`unknown_command`). The file cannot change while the device runs: the card is mounted
once at power-on (a card taken out and put back is not used again until a restart), and only the
device's own saves write `config.json`. Re-reading it would at best undo a `configSet` not yet
saved.
Settings from a card edited on a computer are read at power-on.
 

### `configSchema`
Describes every setting: its key, type, default, limits, unit and help text, so a client can
build a settings form without a list of its own (check `info.features` for `configSchema`). The
descriptions are generated from the same definitions the firmware loads and saves settings with.
Current values are not included; `configList` has those.

The whole description is about 11 KB, more than the device should hold in memory at once, so
it comes in pages of at most 3 KB. Ask for the first page, then for the page at `next` until a
reply has no `next`.

**Arguments** (all optional):

|Argument|Type|Description|
|---|---|---|
|offset|Numeric|Number of the first setting wanted (default 0)|
|key|String|Describe this one setting only (any letter case)|
|help|Boolean|`false` leaves the help texts out: the whole schema then fits two pages|
|nonce|Numeric|Returned in response|

**Example:**
```json
"configSchema": { "offset": 0, "nonce": 5 }
```

**Response:**

|Parameter|Type|Description|
|---|---|---|
|total|Numeric|Number of settings|
|offset|Numeric|Number of the first setting in `items`|
|count|Numeric|Number of settings in `items`|
|next|Numeric|`offset` to ask for next; absent on the last page|
|items|Array|One object per setting, in `configList` order|

Each item:

|Field|Type|Description|
|---|---|---|
|key|String|Name of the setting, as in `configList` and `configSet`|
|type|String|`"int"`, `"bool"`, `"string"` or `"enum"` (a number that stands for one of a few choices)|
|default|\<any>|Value after a factory reset; `null` for a string that has none|
|min, max|Numeric|Smallest and largest value the firmware accepts. Absent where there is no limit of its own (a time in ms may be any positive number)|
|minNonZero|Numeric|The setting is either 0 (off) or at least this|
|maxLen|Numeric|Longest string kept, in bytes|
|values|Array|Names of an enum's choices, for the numbers 0 upwards|
|unit|String|`"ms"`, `"s"`, `"Hz"` or `"%"`|
|secret|Boolean|`true` for the Wi-Fi password: do not display its value|
|localOnly|Boolean|`true` for a setting `configSet` refuses to change (`remote_console_enabled`): show it read-only|
|restart|Boolean|`true` for a setting that takes effect only after a restart (see `configSet`)|
|help|String|Help text, as shown on the device. Six settings have none|

`min`, `max` and `minNonZero` are what the firmware would correct a value to **now**: a few
depend on another setting (`motor_min_speed` cannot exceed `motor_max_speed`,
`od_rhythmic_interval_max_ms` cannot be below `od_rhythmic_interval_min_ms`), so read the schema
again after changing those. `configSet` corrects an out-of-range value instead of refusing it.

```json
"configSchema": {
    "nonce": 5, "total": 62, "offset": 0, "count": 26, "next": 26,
    "items": [
        {"key": "wifi_ssid", "type": "string", "default": "", "maxLen": 64, "help": "Your WiFi SSID."},
        {"key": "wifi_key", "type": "string", "default": "", "maxLen": 64, "secret": true, "help": "…"},
        {"key": "motor_max_speed", "type": "int", "default": 128, "min": 0, "max": 255, "help": "…"},
        {"key": "update_frequency_hz", "type": "int", "default": 50, "min": 1, "max": 100, "unit": "Hz", "help": "…"},
        {"key": "od_mode", "type": "enum", "default": 0, "min": 0, "max": 2,
         "values": ["auto", "rhythmic", "sustained"], "help": "…"},
        {"key": "od_auto_rezero_ms", "type": "int", "default": 0, "min": 0, "minNonZero": 30000, "unit": "ms", "help": "…"}
    ]
}
```

Errors: `invalid_argument` (an `offset` that is not a whole number from 0 to `total`, a `key` that
is not a string, a `help` that is not a boolean), `not_found` (no setting with that `key`),
`failed` (one setting's description does not fit a page; should not happen), `no_memory`. A reply with an error has no `items`.


### `serialCmd`
Since 2.1.1 (`info.features`: `serialCmd`). Runs one **read-only** command of the device's
console and replies with what it printed: the files on the SD card, the settings as the device
holds them, tasks and memory. It is meant for finding out what a device is doing without taking
the card out. `tools/ws-stress/ws_contract.py <device-ip> --serial` checks all of it.

**Off unless the owner turns it on at the device.** `serialCmd` works only while Remote Console
is on: Networking > Remote Console in the device's menu, or `"remote_console_enabled": true` in
`config.json` on the SD card ([Configuration.md](Configuration.md), "Remote Console"). The
setting cannot be changed over the WebSocket or by a plugin (see `configSet`). While it is off,
every `serialCmd` is answered with `"code": "remote_console_off"` and nothing of the request is
looked at.

The WebSocket has no password. With Remote Console on, anyone on your network can list the SD
card and read the text files on it (32 KB or smaller), plugin files and old copies of
`config.json` included. The Wi-Fi password and a file with a private key are never sent (see
below). Leave it off when you do not need it.

**Arguments:**

|Argument|Type|Description|
|---|---|---|
|cmd|String|One command line: 1 to 200 bytes, no line breaks or other control characters, at most 14 words. Quotes and `\` work as on the console (`ls "my folder"`)|
|nonce|Numeric|Returned in response|

**Commands.** Only these run. The list is a list of what is allowed: a console command added to
the firmware later is not reachable here until it is put on it.

|Command|Prints|
|---|---|
|`help`, `help <command>`|The console's commands. It lists all of them, also those that cannot be run here|
|`echo <words>`|Its words, one per line|
|`pwd`|The SD card's folder. Every command starts there; nothing is kept between commands|
|`ls`, `ls <folder>`|The files and folders in a folder of the card|
|`cat <file>`|A text file of the card, 32768 bytes at most|
|`system tasklist`|Every task with the least free stack it has had, and the heap|
|`system time`|The device's clock|
|`config list`|All settings, as the device holds them (JSON)|
|`config get <key>`|One setting|

Everything else is refused with `"code": "not_allowed"`, and the error text names the reason and
the list above. That covers every command that changes something (`cd`, `mkdir`, `rm`, `fget`,
`fput`, `load`, `config set`, `config save`, `config load`, `system restart`, `system color`,
`system screenshot`), the I2C commands (`bus scan`, `bus read`, `bus write`, `bus writestr`),
`run`, the console's one-letter short names, output to a file (`>`, `>>`), options (`cat -b`), a
path with `..` in it, and arguments a command does not take. To change settings use `configSet`;
to put a plugin on the card use `pluginInstall`; recordings are downloaded with `logGet`.

**What is sent.** The first 3072 bytes of the output; more is cut off and the reply has
`"truncated": true`. Bytes that are not valid UTF-8 text arrive as `?`. The Wi-Fi password is
replaced by `********` wherever it appears: in `config list`, `config get wifi_key` and in any
file. `cat` sends no file that is not text (`binary_file`) and no file with a private key in it
(`private_key`): the HTTPS server's key is a file on the card.

**Response:**

|Parameter|Type|Description|
|---|---|---|
|text|String|What the command printed|
|exit|Numeric|The console's result: 0 if the command succeeded, otherwise not (-1: it failed, and `text` says why; 1: wrong arguments)|
|stackFree|Numeric|Bytes of its 8192-byte stack the command never used (for the firmware's developers)|
|truncated|Boolean|Present and `true` if the output was cut at 3072 bytes|
|nonce|Numeric|Same as initial request|

**Example:**
```json
"serialCmd": {
    "cmd": "config get motor_max_speed",
    "nonce": 1234
}
```
```json
"serialCmd": {
    "nonce": 1234,
    "exit": 0,
    "stackFree": 5216,
    "text": "128\n"
}
```

A reply with an error has no `text`. Refused with `code`:

|Code|When|
|---|---|
|`remote_console_off`|Remote Console is off (the default)|
|`invalid_argument`|No `cmd`, not a string, empty, over 200 bytes, a control character in it, or more than 14 words|
|`not_allowed`|The command, or the way it was written, is not on the list|
|`no_sd`|`ls` or `cat` without an SD card|
|`session_active`|`cat` while automatic or plugin mode is running or the motor is on (the card is needed; `ls` and the other commands still work)|
|`recording_active`|`cat` while a recording is being written|
|`too_large`|`cat` of a file over 32768 bytes; the reply has `size` and `maxSize`|
|`binary_file`|`cat` of a file that is not text|
|`private_key`|`cat` of a file with a private key in it|
|`low_memory`|Less than 40960 bytes of memory are free (the reply has `freeHeap` and `minFreeHeap`): a command needs up to 22 KB for a moment, and the device comes first. Try again later|
|`timeout`|No result within 10 seconds. The command is left to end by itself; until it has, `serialCmd` answers `busy`|
|`busy`|An earlier command that timed out is still running|
|`updating`|A firmware update is running|
|`no_memory`|The device could not build the reply|


### `getWiFiStatus`
Since 2.1.1. Returns the Wi-Fi status (same fields as the `wifiStatus` message) in the reply.
Supports `nonce`.

**Example:**
```json
"getWiFiStatus": {}
```
**Reply:**
```json
"getWiFiStatus": { "ssid": "MyNetwork", "ip": "192.0.2.50", "rssi": -61, "connected": true }
```
 

### `getSDStatus`
Since 2.1.1. Returns the SD card's size. Supports `nonce`.

|Field|Type|Description|
|---|---|---|
|size|Numeric|Size of the card in MB (1,000,000 bytes); 0 without a card|
|sizeBytes|Numeric|Size of the card in bytes; 0 without a card|
|type|String|Type of card (always empty)|

The card is mounted once, at power-on, and these are its values then: a card taken out later still
shows its size, and a card put in later shows 0 until a restart. `getState` has the same as
`sdCard`.

**Example:**
```json
"getSDStatus": {}
```
**Reply:**
```json
"getSDStatus": { "size": 7948, "sizeBytes": 7948206080, "type": "" }
```
 

### `setTime`
Since 2.1.1 (`info.features` has `setTime`). Sets the device's clock and/or its time zone, for a
device on a network without internet (it sets its clock from a time server otherwise). Recordings
are named by this clock (`log-YYYYMMDD-HHMMSS.csv` in local time; `log-boot<N>-<seconds>.csv`
before the clock is set).

|Argument|Type|Description|
|---|---|---|
|time|Numeric|Seconds since 1970-01-01 UTC, whole, from 2025-01-01 to 2038-01-19 (the device's clock ends there)|
|timeZone|String|Optional. A POSIX TZ string, stored as the `time_zone` setting ([Configuration.md](Configuration.md), "Recording names")|

`{"setTime": 1764900000}` is short for `{"setTime": {"time": 1764900000}}`. Either argument may be
left out, not both.

The clock is set **only until the device has set it from a time server (SNTP)** in this start:
from then on that time is right, and `timeSet` is `false` with `synced: true`. Until then any
client on the network can set any time in the range, as with every command (there is no
password). A wrong time cannot make a recording replace another: a name already on the card gets
`-1` to `-9`. The time zone is applied and saved whether or not the clock is set. Since
2.1.1-dev.15 it is applied at the control loop's next step (within about 30 ms, longer while the
Update menu is open), so a `time` sent at once may still show the old `local` offset.

The reply has `timeSet`, `synced`, `time` (the clock now, seconds since 1970 UTC), `timeValid`
(the clock reads 2025 or later) and `timeZone`. Refused with `code` `invalid_argument` if `time`
is not a whole number in the range or `timeZone` is not a TZ string; nothing is changed then.
```json
"setTime": {"time": 1764900000, "timeZone": "PST8PDT,M3.2.0,M11.1.0"}
```
**Reply:**
```json
"setTime": {"timeSet": true, "synced": false, "time": 1764900000, "timeValid": true,
            "timeZone": "PST8PDT,M3.2.0,M11.1.0"}
```


### `info`
Since 1.0.2; `apiLevel`, `features`, `readingsMaxHz`, `maxFrame` and `maxDepth` since 2.1.1. Takes
any value (`{}`; an object may carry a `nonce`). The reply:

|Field|Type|Description|
|---|---|---|
|device|String|Always `"Edge-o-Matic 3000"`|
|serial|String|The device's serial number|
|hwVersion|String|Hardware version|
|fwVersion|String|Firmware version, as in `getState`|
|apiLevel|Numeric|1. Goes up by one with each set of additions|
|features|Array|What this build supports; the list is under "Compatibility, errors and limits" above|
|readingsMaxHz|Numeric|Highest `hz` for `streamReadings` (50)|
|maxFrame|Numeric|Largest message the device takes, bytes (4096)|
|maxDepth|Numeric|Deepest nesting of objects and arrays the device takes (8)|

```json
"info": {"nonce": 1}
```


### `time`
Since 1.0.2; replies with the clock since 2.1.1-dev.15 (`info.features` has `timeQuery`; before
that it did nothing and replied only with the `nonce`). Reads the device's clock and changes
nothing; `setTime` is the only command that sets it. Takes any value (`{}`; an object may carry a
`nonce`).

|Field|Type|Description|
|---|---|---|
|time|Numeric|The clock now, seconds since 1970-01-01 UTC|
|timeValid|Boolean|The clock reads 2025 or later: it has been set (by a time server or `setTime`)|
|synced|Boolean|The clock was set from a time server (SNTP) in this start|
|timeZone|String|The `time_zone` setting, a POSIX TZ string|
|local|String|The local time in that zone as ISO 8601 with its offset from UTC, e.g. `"2026-12-04T10:15:00-08:00"` (`+00:00` for UTC). Before the clock is set it reads 1970|

```json
"time": {}
```
**Reply:**
```json
"time": {"time": 1764900000, "timeValid": true, "synced": true,
         "timeZone": "PST8PDT,M3.2.0,M11.1.0", "local": "2025-12-04T18:00:00-08:00"}
```


### `restart`
Since 1.0.2. Restarts the device, like switching it off and on. Takes any value (`{}`; an object
may carry a `nonce`).

Since 2.1.1-dev.15 (`info.features` has `restartReply`) it replies first and restarts about half
a second later, so the reply arrives; then the connection drops. The reply has `restarting: true`
and `recording`: `true` if an SD-card recording is open. That recording is stopped and saved
before the restart, like `recordingStop` (waiting at most 3 s for the card; the device restarts
after that whatever the card does). Then the device closes every WebSocket connection with close
code 1012 ("service restart"), so the clients see the connection end at once, not after a
timeout; a `configSet` sent before is saved (it waits up to 2 s for the card), and the device
restarts, at most about 6 s after the reply. A second `restart` before the device goes down gets
the same reply and changes nothing.

Refused with `code` `session_active` while automatic or plugin mode runs or the motor is on: set
manual mode and motor speed 0 first. Also refused during a firmware update (`busy`), and with
`no_memory` if the device cannot start the restart. A restart already accepted is checked again
after the half second, after the recording is stopped, and right before the device goes down: it
is dropped, with nothing more sent, if a session has started meanwhile (another client, a plugin
or the buttons set a mode other than manual, or the motor on) or a firmware update has begun (the
update restarts the device itself). A dropped restart can be sent again.

Before 2.1.1-dev.15 it restarted at once in any state, without a reply and without closing a
recording.

```json
"restart": {}
```
**Reply:**
```json
"restart": {"restarting": true, "recording": false}
```
 

### `setMode`
Sets the current run mode.

**Arguments:**

|Argument|Type|Description|
|---|---|---|
|mode|String|`automatic` or `manual`, or a run-mode name: `MANUAL_CONTROL`, `AUTOMAITC_CONTROL` (spelled so) or `PLUGIN_CONTROL` (any letter case)|

The value is the bare string. The reply has `mode`: the run mode now, as a run-mode name. Any other
value fails with `invalid_argument`. Automatic or plugin control ends a `stop` (see there); manual
does not.

**Example:**
```json
"setMode": "automatic"
```
**Reply:**
```json
"setMode": {"mode": "AUTOMAITC_CONTROL"}
```
 

### `setMotor`
Sets vibration speed. Will enter manual mode.

**Arguments:**

|Argument|Type|Description|
|---|---|---|
|speed|Byte|0-255 motor speed (a bare number; values outside are clamped)|

The reply has `speed` (the speed set) and, if the device was not in manual mode, `mode`
(`MANUAL_CONTROL`). A value that is not a number fails with `invalid_argument`. A speed above 0
ends a `stop` (see there); 0 does not.

`setMotor` 0 is not a complete stop: it runs on the server task, so a step of automatic mode
already under way can set its own speed just after it, and a plugin can take the motor back at
once. Use `stop` where `info.features` has `stop`.

**Example:**
```json
"setMotor": 128
```
**Reply:**
```json
"setMotor": {"mode": "MANUAL_CONTROL", "speed": 128}
```
 

### `stop`
Stops everything, at once (2.1.1-dev.15; check `info.features` for `stop`): manual mode, motor 0,
and automatic mode's ramp, pattern or cooldown ended, as the device's STOP button does. Unlike
`setMotor` 0 it also holds: until a user action (below), the control loop keeps the motor at 0 on
every step, and plugins cannot take the motor (`request_motor_control`, `start_automatic_control`
and `set_motor_speed` do nothing; the first refusal after a stop is logged). Accessories on the
accessory port get speed 0 at the control loop's next step, as with the STOP button. A Calibrate
motor check ends. An SD-card recording carries on: `stop` does not close it.

The value is not read: send `"stop": true`, or `"stop": {}` to give it a `nonce`. The reply comes
at once, with the state the stop left: `mode` (the run mode, always `MANUAL_CONTROL`), `motor`
(always 0), `stopLatched` (always `true`) and `millis` (the device time, as in `readings`): a
reading with a later `millis` and `stopLatched` `false` shows that the hold was ended after this
stop. It never waits for the SD card, a recording, a settings save or a plugin, and it also works
during a firmware update (it is never answered `busy`). Sending it again is harmless while the hold
lasts; sent after the hold was ended, it stops again.

The device's STOP button is never held up, but a `stop` is: the server runs one command at a time,
for every client, so a `stop` waits for whatever the server is doing when it arrives:
- `recordingStart` or `recordingStop`: up to about 1 s on a slow card, 3 s if the device's control
  loop is held up;
- `configSave`: up to 4 s, waiting for the settings saver to write the card (a card that takes
  longer is answered `save_failed` while the save goes on);
- a browser loading the web page (`GET /`, [WebUI.md](WebUI.md)): about 2 s at most once its
  request has arrived, as the page is cut off then; several loads queued one after another add up;
- any connection whose request or frame arrives only in part: the server waits up to 5 s for each
  further piece (its receive timeout) before it gives up on it.

Commands from **different** clients are not run in the order they arrived. After the server has
been busy, ESP-IDF 4.4 serves the connections with something waiting in the order of their slots
(`httpd_main.c`, `httpd_server` and `httpd_process_session`), not by arrival. So a `setMotor` above 0
sent by another client before the `stop` can still run after it, and end the hold. Commands on one
connection always run in the order sent.

**What ends it** (`stopLatched` in `getState` and `readings` becomes `false`):
- a press of any device button other than STOP, or a turn of the knob (one that moves it), while the
  buttons are not locked (`setLock`): someone is at the device. The STOP button itself does not end
  it;
- `setMode` to automatic or plugin control;
- `setMotor` with a speed above 0 (also a TS-code vibrate command on the serial console).

Nothing else ends it: not `setMode` manual, `setMotor` 0, `configSet`, `pluginEvent`, a plugin
releasing motor control, or a reconnect. It is not saved: after a restart or a power cut the device
starts as always, in manual mode with the motor off and nothing latched.

**Example:**
```json
"stop": true
```
**Reply:**
```json
"stop": {"mode": "MANUAL_CONTROL", "motor": 0, "stopLatched": true, "millis": 1234567}
```


### `streamReadings`
Subscribes to (`true`) or stops (`false`) the `readings` broadcast. Subscribing also subscribes
to system status (`wifiStatus` every 10 seconds, `configList` after settings are saved); `false`
keeps that subscription. Before 2.1.0-rc.3, any value subscribed.

`true` streams at about 15 Hz, as in every earlier version. Since 2.1.1 a client can choose its
own rate with `{"hz": N}` (1 to 50, per connection; check `info.features` for `readingsHz`). The
reply carries the rate used. Each reading is a new sample, so the rate is also limited by the
control loop (about 33-35 Hz on current firmware, lower if `update_frequency_hz` is set below
that, which then also caps `true`); asking for more gives every sample. Firmware
without rate support treats the object as `true`, so it is always safe to send. A non-numeric
`hz` fails with `"code": "invalid_argument"`.

**Examples:**
```json
"streamReadings": false
```
```json
"streamReadings": { "hz": 30, "nonce": 7 }
```
**Reply** (object form only):
```json
"streamReadings": { "nonce": 7, "hz": 30 }
```
 

### `streamEvents`
Since 2.1.0-rc.3. Subscribes to (`true`) or stops (`false`) device events, delivered as `event`
messages as they happen. Clients that do not subscribe receive nothing new.

**Example:**
```json
"streamEvents": true
```
 

### `getState`
Since 2.1.0-rc.5. Returns a snapshot of the device state, so a client can resync right after
connecting without waiting for `readings`. Supports `nonce`.

Since 2.1.1-dev.15, `{"getState": {"resetControlGap": true}}` replies the same and then starts
`controlGapMaxMs` afresh, to measure one session on its own: the reply still has the values from
before the reset. Any other value changes nothing. There is one figure for the device: a reset
by one client also resets it for every other.

|Field|Type|Description|
|---|---|---|
|runMode|String|`MANUAL_CONTROL`, `AUTOMAITC_CONTROL` (sic) or `PLUGIN_CONTROL`|
|mode|Numeric|0 manual, 1 automatic, 2 plugin|
|motor|Numeric|Current motor speed (0-255)|
|motorMax|Numeric|Configured maximum motor speed|
|arousal|Numeric|Current arousal value|
|threshold|Numeric|Arousal threshold (`sensitivity_threshold`) as configured. The limit in effect, with a plugin's offset, is `threshold` in `readings`|
|pressure|Numeric|Last pressure reading|
|denials|Numeric|Denials since boot or the last reset|
|pluginControl|Boolean|A plugin holds motor control|
|stopLatched|Boolean|A `stop` holds: plugins cannot take the motor until a user action (2.1.1-dev.15; see `stop`)|
|recording|Boolean|An SD-card recording (CSV) is running (since 2.1.1, feature `recordingState`)|
|recordingDropped|Numeric|Since 2.1.1 (feature `recordingControl`): rows the running recording has lost, or else the last one since power-on, because the SD card fell more than about 1.3 s (at 100 Hz; 3.8 s at the usual 34 Hz) behind. Normally 0. A lost row's events and marks go into the next row, so the file shows a gap in `millis` but no lost event.|
|recordingWriterStackMin|Numeric|Since 2.1.1 (feature `recordingControl`): the least free stack, in bytes, any recording's writer task has had since power-on, the card's error paths included; 0 before the first recording. A diagnostic: the stack is 6144 bytes, and a figure under about 512 is worth reporting.|
|sdCard|Boolean|Since 2.1.1-dev.15: an SD card was mounted at power-on. The card is mounted only then, so a card taken out later is not noticed (and one put in later is not used) until a restart. `getSDStatus` has its size|
|recordingName|String or null|Since 2.1.1-dev.15: the file name of the open recording (`"log-20261204-101500.csv"`, as `logList` names it), also while a stopped one is still being saved; `null` if none is open|
|recordingElapsedMs|Numeric or null|Since 2.1.1-dev.15: ms since the running recording started; `null` when none is running|
|timeValid|Boolean|Since 2.1.1-dev.15: the clock is set (reads 2025 or later), by a time server or `setTime`. Recordings are named by date only then|
|timeSynced|Boolean|Since 2.1.1-dev.15: the clock was set from a time server (SNTP) in this start|
|calibration|Object|Only present after "Calibrate Limit" (Edging Settings) has reached its result since power-on (since 2.1.1, feature `calibration`): `{"rest", "noise", "squeeze", "suggested"}` in sensor counts, `"pickup"` (noise with the motor running; absent if the motor check was skipped or stopped) and `"applied"` (the suggested limit was made the Arousal Limit). See doc/Configuration.md, "Calibrating your limit".|
|lock|Object|`{"locked": bool, "reason": string}`: the button/encoder lock|
|detection|Object|`{"armed": bool, "state": string}`: orgasm detection|
|wifiOn, btOn|Boolean|Configured radio state|
|freeHeap|Numeric|Free internal heap, bytes|
|minFreeHeap|Numeric|Since 2.1.1-dev.15: the least free internal heap there has been since power-on, bytes|
|largestFreeBlock|Numeric|Since 2.1.1-dev.15: the largest block of internal (8-bit capable) heap one allocation can get now, bytes. Much less than `freeHeap` means the heap is fragmented|
|wifiRssi|Numeric or null|Since 2.1.1-dev.15: the Wi-Fi signal, dBm; `null` when the device is not connected to a network|
|resetReason|String|Since 2.1.1-dev.15: why the device last started: `poweron`, `sw` (a restart: menu, `restart`, an update), `panic` (a crash), `task_wdt`, `int_wdt`, `wdt` (watchdogs), `brownout` (supply voltage too low), `deepsleep`, `ext`, `sdio` or `unknown`|
|controlGapMaxMs|Numeric|Since 2.1.1-dev.15: the longest time between two steps of the control loop (arousal, motor and detection; normally 1000 / `update_frequency_hz` + 1 ms, about 30 ms), ms, since its first step after power-on or since the last `resetControlGap`. 0 until there have been two steps. A long one means the loop stalled (the card, the display, a plugin). It also counts the time spent in the device's Update menu and in menu actions that keep the loop waiting (a blocking message such as "Saving...", disconnecting accessories), during which no control step runs|
|controlGapMaxAt|Numeric|Since 2.1.1-dev.15: `millis` of the step that ended that longest gap; 0 if none yet|
|stacks|Object|Since 2.1.1-dev.15: the least free stack there has been since power-on, in bytes, of each task: `main` (the control loop, which also runs the display and the hardware ticks), `plugin` (plugin drivers) and `httpd` (the web server task that runs WebSocket commands). `null` for a task not started yet. Close to 0 means that task nearly overflowed its stack|
|readingsDropped|Numeric|Since 2.1.1 (feature `readingsDropped`): `readings` frames that were due to this connection at its rate but not sent, because the network had not yet taken the earlier ones or free heap was below 20480 bytes. Counted from when the connection opened. See `readings`, "Memory and dropped readings"|
|readingsSkipped|Numeric|Since 2.1.1 (feature `readingsDropped`): control samples since power-on for which no `readings` frame was built at all while a client was subscribed (free heap below 20480 bytes, or the device still busy sending the previous one). These are lost for every subscriber|
|clients|Numeric|Since 2.1.1 (feature `clientList`): WebSocket connections open now, this one included. Plain HTTP requests are not counted. `clientList` says who they are|
|readingsSubscribers|Numeric|Since 2.1.1 (feature `clientList`): how many of them are subscribed to `readings`|
|fwVersion|String|Firmware version|
|millis|Numeric|Millisecond timestamp|

**Example:**
```json
"getState": {"nonce": 7}
```

### `clientList`
Since 2.1.1 (feature `clientList`). Lists every WebSocket connection, so you can see who else is
connected and what they take, for example an app that connected by itself and is subscribed to
readings. Supports `nonce`. The reply is `{"clients": [...]}`, one object per connection:

|Field|Type|Description|
|---|---|---|
|id|Numeric|The connection's number: no other connection since power-on has had it|
|you|Boolean|Only on your own connection: `true`|
|ip, port|String, Numeric|The other end's address and port (`ip` is `""` if it could not be read)|
|connectedMs|Numeric|How long it has been connected, ms|
|readingsHz|Numeric|The `readings` rate it asked for (`streamReadings`), to 0.1 Hz; 0 if not subscribed|
|events|Boolean|Subscribed to `streamEvents`|
|readingsDropped|Numeric|As in `getState`, for that connection|
|lastCommandAgoMs|Numeric|How long ago it last sent a command, ms. Absent if it has sent none|

The device has no access control on its network (no password, token or Origin check: the owner's
decision), so any client on the network can see these addresses, as it can already do everything
else.

```json
"clientList": {"nonce": 3}
```
```json
"clientList": {"nonce": 3, "clients": [
    {"id": 7, "you": true, "ip": "192.0.2.10", "port": 52144, "connectedMs": 1520, "readingsHz": 0,
     "events": false, "readingsDropped": 0, "lastCommandAgoMs": 0},
    {"id": 4, "ip": "192.0.2.23", "port": 50311, "connectedMs": 3604112, "readingsHz": 14.9,
     "events": true, "readingsDropped": 12, "lastCommandAgoMs": 3603990}]}
```

### `resetDenials`
Since 2.1.0-rc.5. Resets the denial counter, like "Reset Denial Count" on the device. Responds
with `{"denials": 0}`.
```json
"resetDenials": {}
```

### `mark`
Since 2.1.1 (feature `mark`). Writes a mark into the running SD-card recording: the next row of
the CSV gets `mark1` to `mark9` in its `events` column. Use it to note moments from a script or
another device. Nothing else changes: marks do not affect the motor, arousal or plugins.

The value is the mark number, 1 to 9. `true`, or an object without `id`, means 1. The object form
supports `nonce`. Any other value fails with `"code": "invalid_argument"`.

The reply has the `id` used and `recording`: `true` if a recording is open and took the mark,
`false` if none is open (then nothing is written). Subscribers to `streamEvents` get a `mark`
event for every valid request, and for every mark set with the knob (`record_knob_marks`).

**Examples:**
```json
"mark": 2
```
```json
"mark": { "id": 2, "nonce": 7 }
```
**Reply:**
```json
"mark": { "nonce": 7, "id": 2, "recording": true }
```

### `recordingStart` and `recordingStop`
Since 2.1.1 (feature `recordingControl`). Start or stop the SD-card recording, like "Start
Recording" and "Stop Recording" in the Edging Menu, but without a message on the device's screen
(the recording mark on the screen shows it). Both take `{}` and support `nonce`. Starting while a
recording runs, or stopping while none does, changes nothing and is not an error: the reply
reports the current state.

The device carries the request out at the next step of its control loop and then replies, usually
within a few hundred milliseconds (opening the file, or the last save of a stop). The reply has
`recording` (whether a recording is running now) and `name`: the recording now running after a
start, the one just stopped after a stop (absent if there is none).

A start opens the file in the background: the reply waits up to a second for that. If the card is
slower, the reply has `"starting": true` and no `name`: the recording runs (`recording` is
`true`), and `logList` shows its file once it is open. A start while an earlier start's file is
still being opened waits for that open the same way, and replies `"starting": true` too if it is
slow. If the file cannot be opened, a start that
waited replies `open_failed`; after `"starting": true` the recording ends on its own (`getState`
`recording` goes `false`) and the device shows "Error opening logfile!".

A stop ends the recording at once: `recording` is `false` from then on (in `getState` too), and
the device saves and closes the file in the background, which a slow card can make take a while.
The reply waits up to a second for that. If it is done, the reply has `dropped` (the recording's
rows lost because the card fell behind, normally 0; see `getState`, `recordingDropped`) and
`writerStackFree` (the least free stack its writer task had, bytes; a diagnostic), or the error
`save_failed`. If not, it has `"saving": true` instead and no error: the result is not known yet.
Until the file is closed, `logList` shows it with `"recording": true`, `logGet` and `serialCmd cat`
are refused with `recording_active`, and a start is refused with `saving`.

A recording started here is like one started from the menu: `record_auto_sessions` never finishes
it. While it runs, `logGet` and `serialCmd cat` are refused with `recording_active`; stop it
first.

Refused with `code`: `no_sd` (no SD card), `open_failed` (the file could not be opened),
`save_failed` (stopped, but the last rows did not all reach the card), `saving` (a start while the
last recording is still being saved; try again shortly), `timeout` (the control loop did not get
to it within 3 seconds, or a firmware update is starting; the request is withdrawn and not carried
out later, unless the loop had already begun it, so read `getState` before asking again), `busy`
(firmware update).
```json
"recordingStart": { "nonce": 3 }
```
```json
"recordingStart": { "nonce": 3, "recording": true, "name": "log-20261204-101500.csv" }
```
```json
"recordingStop": {}
```
```json
"recordingStop": { "recording": false, "name": "log-20261204-101500.csv", "dropped": 0,
                   "writerStackFree": 3500 }
```
With a card that is slow to finish:
```json
"recordingStop": { "recording": false, "name": "log-20261204-101500.csv", "saving": true }
```

### `setLock`
Since 2.1.0-rc.5. Locks or unlocks the device buttons and encoder. Holding BACK+OK for 5 seconds
on the device always unlocks. Responds with the resulting `locked` and `reason`; subscribers to
`streamEvents` get a `lock_changed` event.

|Argument|Type|Description|
|---|---|---|
|locked|Boolean|Required|
|reason|String|Optional, shown with the lock (default `Remote lock`)|

```json
"setLock": {"locked": true, "reason": "Session running"}
```

### `pluginList`
Since 2.1.0-rc.5. Lists loaded plugins: `{"plugins": [{"name", "displayName", "type",
"description"}]}`. `type` is `feature` or `ble_driver`.

Since 2.1.1 the reply also has `skipped` when the start-up guard kept a plugin from loading at this
boot: `[{"path": "/plugins/foo/plugin.json", "reason": "crash", "turnedOff": true}]`. Before each
plugin file is loaded at start-up, the device notes its path in its own flash memory (NVS) and
clears the note when the load returns. A note found at the next start means that start ended
while loading that file:

- `reason` `crash`: the last start ended in a crash or watchdog reset there. The file is turned
  off at once.
- `reason` `powerOff`: the last **two** starts in a row were switched off (or browned out, or
  restarted) while loading that same file. One is not enough: that is just the power switch.
  This also catches a plugin that hangs while loading: the device does not reset itself on a
  hang, so it takes two power cycles.
- `turnedOff`: the file was renamed to `.off`, as `pluginRemove` does (a `plugin.prev` next to it
  is deleted). `false` if the rename failed: the file is then skipped, and the rename tried again,
  at every start until it works.

The device shows "Boot failed in plugin:" and the file. To have the plugin back, install it again
(`pluginInstall`) or rename the `.off` file back. Only loading is guarded: a plugin that crashes
later, while it runs, is not turned off, and the device may keep restarting into it; remove it with
`pluginRemove` or from the card.
```json
"pluginList": {}
```

### `pluginEvent`
Since 2.1.0-rc.5. Runs a feature plugin's `remote_<event>` handler. Plugins choose what can be
triggered by naming handlers `remote_*` (see `doc/PluginHostAPI.md`).

|Argument|Type|Description|
|---|---|---|
|plugin|String|Plugin name, as in `pluginList`|
|event|String|Handler name without the `remote_` prefix: lowercase letters, digits, `_`, up to 24 characters|
|value|Numeric|Optional argument passed to the handler (default 0)|

The response has `plugin`, `event` (the handler's full name, `remote_<event>`), `handled: true`
and the handler's `status`; a `status` other than 0 also gives `errno: -1` and `code` `failed`.
Otherwise it has `errno: 1`, `code` `invalid_argument` and an `error`: `plugin not loaded`,
`plugin has no handler for this event`, or `driver plugins cannot take remote events` (a missing
`plugin` or a bad `event` name gives the same code without an `error` text).
```json
"pluginEvent": {"plugin": "smart-lock", "event": "release", "value": 0}
```

### `pluginInstall`
Since 2.1.1 (`info.features` has `pluginInstall`). Puts a plugin's JSON file on the SD card, in
pieces. The plugin is loaded at the next restart, like one copied to the card by hand; nothing
changes in the plugins that are running. `tools/plugin_install.py <device-ip> plugin.json` does
all of the following.

1. **Begin:** `{"name", "size", "crc32"}`. `name` is the plugin's `"name"` (1 to 32 letters,
   digits, `-` and `_`). `size` is the file's length in bytes, at most 49152. `crc32` is
   optional: the CRC-32 of the whole file (as zlib computes it), checked at the end. The reply
   has `chunk` (the most bytes one piece may carry, 2048), `next` (0) and `replaces` (a plugin
   file of this name is there already). Beginning again starts over; so does another client that
   begins, as there is one upload at a time.
2. **Pieces:** `{"name", "offset", "data"}`, in order. `data` is up to `chunk` bytes of the file
   in base64 (standard alphabet, padded, no line breaks) and `offset` is where they go, which
   must be the reply's last `next`. Each reply has the new `next`.
3. The reply to the piece that completes the file has `installed: true`, the plugin's
   `version`, the `path` on the card, `replaced` and `restartNeeded: true`. The device shows a
   message and sends a `plugin_installed` event. Send `restart` when it suits (it is refused while
   a session runs; see `restart`).

`{"name", "abort": true}` gives up an upload (`aborted` says whether there was one).

The file is put together under another name and takes the plugin's place only when it is
complete: all bytes arrived, the checksum matches, and what was written to the card reads back
the same. Before that it must be one JSON object, well-formed, nested at most 24 levels deep,
and its `"name"` must be the `name` given. A plugin that is loaded is replaced where it was loaded
from; any other goes to `/plugins/<name>/plugin.json`. `name` cannot name a path, so nothing
outside `/plugins` can be written.

Refused with `code`:

|Code|When|
|---|---|
|`session_active`|Automatic or plugin mode is running, or the motor is on. Set manual mode and motor speed 0 first (`setMode`, `setMotor`). Checked for every piece.|
|`updating`, `no_sd`|A firmware update is running; there is no SD card.|
|`invalid_argument`|A missing or malformed argument: the name, a size of 0, data that is not base64 or longer than `chunk`, more data than `size`.|
|`too_large`|`size` is above the limit, which the reply gives as `maxSize`.|
|`no_upload`|A piece for a name no upload was begun for (or one that has ended).|
|`bad_offset`|Not the offset expected; the reply's `next` is. The upload goes on.|
|`invalid_json`|Not a JSON object, not well-formed, or nested too deep. The upload has ended.|
|`crc_mismatch`, `name_mismatch`|At the end: the checksum differs; the file's `"name"` (in the reply as `pluginName`) is not `name`. The upload has ended.|
|`write_failed`|The card could not be written, or did not hold what was sent. The upload has ended.|
|`failed`|At the begin: the plugin is loaded from a file whose name does not end in `.json`, which cannot be replaced this way.|
|`no_memory`|The device ran short of memory. An upload being begun has ended.|

Installing over a plugin that was removed (`pluginRemove`) and then installed again deletes the old
`plugin.off`. After an error that ends the upload the plugin that was installed before is still in place.
The device does not check what the plugin does, only that the loader can read it: a plugin runs
with the permissions it asks for, as one copied to the card does.
```json
"pluginInstall": {"name": "smart-lock", "size": 28713, "crc32": 2804096581}
"pluginInstall": {"name": "smart-lock", "offset": 0, "data": "eyJuYW1lIjoic21hcnQtbG9jayIs…"}
```
```json
"pluginInstall": {"name": "smart-lock", "next": 28713, "version": "0.2.0",
                  "path": "/plugins/smart-lock/plugin.json", "replaced": true,
                  "restartNeeded": true, "installed": true}
```

### `pluginRemove`
Since 2.1.1 (`info.features` has `pluginRemove`). Turns a plugin off from the next restart by
renaming its file from `.json` to `.off` (`plugin.json` becomes `plugin.off`). Nothing is deleted:
to have the plugin back, rename the file back on the card, or install it again with
`pluginInstall`. Its settings in `/plugincfg` stay. A running plugin is not stopped; it runs
until the device restarts.

`{"name"}`: the plugin's `"name"`, as for `pluginInstall`. Every file the plugin could be loaded
from is renamed: the one it was loaded from, `/plugins/<name>/plugin.json` and
`/plugins/<name>.json`. A `.off` left by an earlier removal is replaced, and a `plugin.prev` left
by an install that was cut short is deleted; while a `plugin.off` is there, the device never puts
a `plugin.prev` back at start-up. An upload of the same plugin that is under way ends.

The reply has `removed: true`, `paths` (the `.off` files on the card) and `restartNeeded` (the
plugin is loaded now, so it runs until a restart). Removing again before the restart answers the
same; nothing more is renamed.

Refused with `code`, like `pluginInstall`: `session_active`, `updating`, `no_sd`,
`invalid_argument` (the name), `not_found` (no `.json` or `.off` file of this name; `removed` is
`false`), `write_failed` (a rename failed; sending the command again finishes the job), `no_memory`
(nothing was renamed), `path_too_long` (the file the plugin was loaded from has a path longer than
the device handles here, 127 characters with the mount point; nothing was renamed: rename it on
the card). The name is compared ignoring case, as the card does: removing `Foo` turns off the
loaded plugin `foo`, with `restartNeeded`, and ends an upload of `foo`.
```json
"pluginRemove": {"name": "smart-lock"}
```
```json
"pluginRemove": {"name": "smart-lock", "paths": ["/plugins/smart-lock/plugin.off"],
                 "removed": true, "restartNeeded": true}
```

### `logList`
Since 2.1.1 (`info.features` has `logGet`). Lists the recordings on the SD card: the `.csv`
files in its top folder, where the device writes them. Works at any time except during a
firmware update.

|Argument|Type|Description|
|---|---|---|
|offset|Numeric|Optional: how many recordings to skip (default 0). Use the `next` of the reply before.|

The reply has `logs`, an array of `{"name", "size"}` (bytes) in the order the card lists them,
with `"recording": true` on the one being written now (or, after a stop, still being saved); `offset` and `count`; and `next` if there
are more (a reply carries about 60). Names sort by date when the device's clock was set.

Refused with `code`: `invalid_argument` (an `offset` that is not a whole number), `updating`,
`no_sd`, `read_failed` (the card's folder could not be read), `no_memory`.
```json
"logList": {"offset": 0, "count": 2, "logs": [
    {"name": "log-20261203-220000.csv", "size": 133826},
    {"name": "log-20261204-093000.csv", "size": 684545, "recording": true}]}
```

### `logGet`
Since 2.1.1. Reads a piece of a recording. `tools/recording_download.py <device-ip>` lists the
recordings and downloads them with this command.

|Argument|Type|Description|
|---|---|---|
|name|String|The file's name as `logList` gives it. A plain `.csv` name: no folders.|
|offset|Numeric|Optional: where to start, in bytes (default 0)|
|length|Numeric|Optional: the most bytes to send, 1 to 2048 (default 2048)|

The reply has `data` (the bytes in base64), `length` (how many bytes that is), `crc32` (their
CRC-32, as zlib computes it), `size` (the file's size), `offset`, `next` (the offset to ask for
next) and `eof` (true when this piece reaches the end). Each request stands alone: the device
keeps nothing between them, so a download can stop and go on at any offset. A megabyte takes
about 490 requests.

Refused with `code`: `session_active` (automatic or plugin mode is running or the motor is on),
`recording_active` (a recording is being written, this one or another, or a stopped one is still
being saved; wait until it has ended), `updating`, `no_sd`, `invalid_argument` (the name is not a
plain `.csv` name, or a bad offset or length; for a bad offset or length the reply has `chunk`,
2048), `not_found` (`errno` 255), `bad_offset` (past the end; the reply has `size`),
`read_failed`, `no_memory`.
```json
"logGet": {"name": "log-20261203-220000.csv", "offset": 0}
```
```json
"logGet": {"name": "log-20261203-220000.csv", "size": 133826, "offset": 0, "length": 2048,
           "crc32": 1140678851, "next": 2048, "eof": false, "data": "bWlsbGlzLHByZXNzdXJlLGF2…"}
```

### `getDevices`
Since 2.1.0-rc.5. Bluetooth devices currently bound to a driver plugin:
`{"devices": [{"name": "LVS-Hush", "plugin": "lovense-driver"}]}`.
```json
"getDevices": {}
```

## Server Responses
Your application should be prepared to handle these messages streamed from the server. The actual data may change as 
this is a printed document and not live documentation. See GitHub for more up-to-date details.


### `configList`
A listing of the current configuration: the reply to `configList`, and, without a `nonce` or
`_filename`, a message to clients subscribed with `streamReadings` each time changed settings
have been saved to the card.

**Parameters:**

|Parameter|Type|Description|
|---|---|---|
|*|<any>|Current serialized configuration|

**Example:**
```json
"configList": {
    "motor_max_speed": 255,
    "wifi_on": false
}
```
 

### `serialCmd`
The response from a console command (see `serialCmd` under Server Commands for all fields and
error codes).

**Parameters:**

|Parameter|Type|Description|
|---|---|---|
|text|String|Output text from command|
|exit|Numeric|0 if the command succeeded|
|nonce|Numeric|Same as initial request|

**Example:**
```json
"serialCmd": {
    "nonce": 1234,
    "exit": 0,
    "text": "Time: Fri Dec  4 09:30:00 2026\n"
}
```
 

### `wifiStatus`
The current Wi-Fi connection status, sent every 10 seconds to clients subscribed with
`streamReadings`.

**Parameters:**

|Parameter|Type|Description|
|---|---|---|
|ssid|String|The configured network SSID|
|ip|String|Device IP Address (`""` when not connected; always `""` before 2.1.1)|
|rssi|Numeric|RSSI Value (signal strength; `-1` when not connected; always `-1` before 2.1.1)|
|connected|Boolean|Since 2.1.1. Whether the device is connected to the network|

**Example:**
```json
"wifiStatus": {
    "rssi": -56,
    "ssid": "MyNetwork",
    "ip": "192.0.2.50",
    "connected": true
}
```
 

### `readings`
A collection of current readings and device status, for clients subscribed with `streamReadings`.
One frame is built for each sample of the control loop (about 35 a second) and each client gets
as many of them as the rate it asked for allows (15 a second unless it asked for more).

**Parameters:**

|Parameter|Type|Description|
|---|---|---|
|pressure|Numeric|Current pressure reading|
|pavg|Numeric|Rolling pressure average|
|motor|Numeric|Current vibrator speed|
|arousal|Numeric|Current arousal value|
|denials|Numeric|Denials since boot or "Reset Denial Count", as on the device screen (2.1.0-rc.3+)|
|millis|Numeric|Millisecond timestamp of the moment the frame was built (send time)|
|runMode|String|`MANUAL_CONTROL`, `AUTOMAITC_CONTROL` (spelled so) or `PLUGIN_CONTROL`|
|detectState|String|State of the orgasm detector|
|detectBaseline|Numeric|The detector's resting pressure|
|detectPeakCount, detectSustainedMs, detectLastIntervalMs|Numeric|The detector's count of rhythmic peaks, time in a sustained clench, and time between the last two peaks|
|stopLatched|Boolean|A `stop` holds (2.1.1-dev.15, `info.features` has `stop`; see `stop`)|

Since 2.1.1 (check `info.features` for `readingsFull`), every frame also says which control
sample it is and carries the rest of what a row of an SD-card recording holds:

|Parameter|Type|Description|
|---|---|---|
|seq|Numeric|Number of the control sample this frame describes, counted from 1 at power-on; one more for every sample the control loop takes. A step of more than 1 between two frames means that many samples minus one were not sent to you (your rate is lower than the sample rate, or the device or network was busy). The same number twice is the same sample sent again. A gap is a sign of dropped frames only when you asked for at least the sample rate; `getState` counts them either way (see "Memory and dropped readings" below).|
|sampleMs|Numeric|Time of that sample, on the same clock as `millis`. `millis` is when the frame was built, a moment later. Rows of a recording are timed by this clock: the recording's `millis` column is `sampleMs` minus the time the recording started.|
|threshold|Numeric|The limit arousal was compared with in that sample: `sensitivity_threshold` plus the offset a plugin has set, never less than 10 and, when `arousal_limit_floor_percent` (Limit Floor) is above 0, never less than that percentage of `sensitivity_threshold`; the floor only holds back an offset that lowers the limit (doc/Configuration.md, "Limit Floor"). This is the recording's `sensitivity_threshold` column. `getState` reports the configured `sensitivity_threshold` without the offset.|
|detectMode|String|`"R"` if the orgasm detector's last detection was by rhythm, `"S"` if by sustained clench (and before any detection): the recording's `detect_mode_used` column.|
|ctl|String|What automatic mode is doing: `"running"` (motor on, watching the limit), `"cooldown"` (motor stopped after a denial) or `"resuming"` (motor restarted, `arousal_holdoff_ms` not over yet). Only automatic mode changes it; in manual and plugin mode it keeps its last value, so read it together with `runMode`.|
|ctlLeftMs|Numeric|Milliseconds of cooldown left at that sample: `cooldown_delay_ms` plus the random extra time drawn for this cooldown (up to `cooldown_random_ms`), minus the time spent. A squeeze that takes arousal over the limit during the cooldown starts it again. 0 when not in an automatic-mode cooldown.|
|trough|Numeric|The low point squeezes are measured from, in pressure units (0-65535): the lowest pressure since the last squeeze that counted (the averaged pressure with `use_average_values`), following the pressure slowly upward if `arousal_drift_follow_s` is set. When the pressure turns down after rising at least `arousal_peak_min_amplitude` above it (a tenth of the limit if that is 0), the height above `trough` is added to arousal. It is not the orgasm detector's `detectBaseline`. Recordings have no column for it.|

`seq`, `sampleMs`, `threshold`, `ctl`, `ctlLeftMs` and `trough` are stored together at the end
of a control sample and read together, so they always describe the same sample. The other values
are read when the frame is built, before the next sample is taken.

**Example:**
```json
"readings": {
    "pressure": 1029,
    "pavg": 1028,
    "motor": 0,
    "arousal": 612,
    "denials": 12,
    "millis": 198455,
    "runMode": "AUTOMAITC_CONTROL",
    "detectState": "IDLE",
    "detectBaseline": 1028,
    "detectPeakCount": 0,
    "detectSustainedMs": 0,
    "detectLastIntervalMs": 0,
    "threshold": 600,
    "detectMode": "S",
    "seq": 7012,
    "sampleMs": 198452,
    "ctl": "cooldown",
    "ctlLeftMs": 1240,
    "trough": 1020
}
```

**Memory and dropped readings.** Since 2.1.1 (feature `readingsDropped`), the device drops
`readings` frames instead of running short of memory. Every frame sent stays in the device's
network stack, at about 1.5 KB whatever its length, until your client acknowledges it, so a fast
stream over a slow or busy Wi-Fi link holds memory for as long as the link lags. Now:

- A frame due to a connection is not sent while that connection's earlier frames are mostly
  unacknowledged (more than about 2.9 KB of its 5.7 KB TCP send buffer, or 8 segments). That
  holds each connection to about 5 unacknowledged readings, roughly 8 KB, where it was about 10
  (14 KB) before.
- No frame is built or sent while free heap is below 20480 bytes.
- If a connection takes no readings for 5 seconds because its earlier frames are still not
  acknowledged, it is treated as gone and closed, as before when its send buffer was full.

Dropped frames show as a gap in `seq` and are counted in `getState` (`readingsDropped` for your
connection, `readingsSkipped` for samples no one got). `event` messages and command replies are
never dropped this way; an `event` is lost only if the connection's send buffer is completely full
at that moment, which keeping readings back makes rare. If you see `readingsDropped` climb, ask for
a lower `hz`.


 

### `event`
Since 2.1.0-rc.3, sent to clients subscribed with `streamEvents`. Event names match the plugin
event names. `edge_start` (since 2.1.0-rc.5) fires when orgasm detection starts tracking a
sustained clench; it and `orgasm_start` are only sent while orgasm detection is armed.

**Parameters:**

|Parameter|Type|Description|
|---|---|---|
|name|String|`edge_start`, `orgasm_denial`, `orgasm_permit`, `orgasm_start`, `mode_set`, `lock_changed`, `config_changed`, `device_connect`, `device_disconnect`, `mark` or `plugin_installed`|
|value|Numeric|For `mode_set`, the new mode number (0 manual, 1 automatic, 2 plugin). For `lock_changed` and `device_*`, 1 or 0. For `config_changed`, 0 (send `configList` to read the new settings). For `mark`, the mark number (1-9). For `plugin_installed`, the file's size in bytes. For the arousal events, the arousal level when the event fired (before 2.1.0-rc.5 this was always 0).|
|millis|Numeric|Millisecond timestamp|
|runMode|String|`mode_set` only: the new run mode (e.g. `MANUAL_CONTROL`)|
|locked, reason|Boolean, String|`lock_changed` only (2.1.0-rc.5+)|
|reason|String|`orgasm_denial` (2.1.1+, `info.features` has `denialReason`): `"limit"` when arousal was over the limit (`threshold` in `readings`), `"earlyStop"` when it was not yet, and the motor was stopped because the squeeze still rising would take it over (`arousal_early_stop`). Plugins receive the event unchanged.|
|device, plugin|String|`device_connect` / `device_disconnect` only: device name and driver plugin (2.1.0-rc.5+)|
|plugin, version|String|`plugin_installed` only (2.1.1+): a plugin file was put on the card with `pluginInstall`; its name and `"version"` (empty if it has none). The plugin is loaded at the next restart. Not a plugin event.|
|recording|Boolean|`mark` only (2.1.1+): the mark was written into an SD-card recording. Sent for marks from the knob and from the `mark` command; a mark is not a plugin event.|

**Example:**
```json
"event": {
    "name": "orgasm_denial",
    "value": 612,
    "millis": 198452,
    "reason": "limit"
}
```
