# Web page

Since 2.1.1-dev.15 the device serves its own control page. Open it in a browser on the same
network:

```
http://<device address>/        for example http://eom3k.local/
```

The page and the WebSocket share that one address: a browser asking for `/` gets the page, and the
page connects its WebSocket to the same `/`. Apps that use the WebSocket keep connecting to `/` as
before ([WebSocket.md](WebSocket.md)); nothing changes for them. There is no other address (no
`/ui`).

The page is built into the firmware: it needs no internet, no app and no install. It works on a
phone and on a computer. It follows the phone or computer's own light or dark setting, and is
dark when there is no setting.

## Pages

| Page | What it does |
|---|---|
| Live | Arousal against the limit, motor, mode, denials, orgasm detection and pressure, a chart of the last 15, 30 or 60 seconds (10 readings a second; 5, 20 or 30 on request; back to 10 if the device has to drop some), and the device's events |
| Control | Manual or automatic mode, the motor speed (manual mode only), quick settings (Arousal Limit, motor speeds and ramp, Early Stop, Clench Arousal Boost, Detection Armed, Vibration Mode), denial reset, and unlocking the device's buttons |
| Settings | Every setting, grouped as in the menus and the [User Guide](UserGuide.md) (detection in four groups), with its range and help from the device. Changes are saved together; a setting that needs a restart says so, and the page offers the restart |
| Recordings | Start and stop the SD-card recording, marks 1 to 9, the recordings on the card, downloads (each 2 KB piece checked against its CRC-32), and a chart of a recording |
| Plugins | The plugins loaded and those the start-up guard skipped, install a plugin file (at most 48 KB), remove one. Both take effect at the next restart |
| Device | Firmware, memory, Wi-Fi signal, why it last started, the longest control-loop gap (with a reset), free stack per task, the WebSocket connections, Wi-Fi and SD card, the clock (set it from the browser when the device has no time server), save the settings file now, restart |

The big **STOP** button stays at the bottom of every page.

## STOP

STOP sends `{"stop": true}` (firmware 2.1.1-dev.15 and later, which list `stop` in
`info.features`): manual mode and motor 0 at once, as the device's own STOP button does, carried
out again by the device's control loop, and **held**: no automatic-mode step and no plugin can
start the motor again until you do something yourself (press a button or turn the knob on the
device, choose Automatic, or set a speed). The Control page says so while it holds
(`stopLatched` in the readings). A recording keeps running. doc/WebSocket.md, "stop".

Older firmware gets `{"setMotor": 0}`, the same as the device's own stop button. Before the page
knows which firmware it talks to (just after connecting), it sends both in one frame.

The page sends it at once, on its open connection, even while a download, an upload or a save is
running; it does not wait for them. With `stop`, it sends it again (after 0.15 and 0.5 seconds)
only while the device has not yet replied with the hold set (a busy device); once it has, the hold
itself redoes the stop on every control pass. With `setMotor` it always sends it twice more. It
never sends it again once you set the motor or the mode. Then it checks the readings: once the device reports manual
mode with the motor at 0 (and, with `stop`, the hold) the button shows **STOPPED**. If it still sees
the motor running it sends STOP again (twice at most); if that does not hold either it shows
**NOT CONFIRMED: PRESS AGAIN**.

If the device reports that the hold was ended after this STOP (someone pressed a button or turned
the knob on the device, or used another page), that was a person's choice and stands: the page
sends nothing more, whatever the motor does, and the button shows **STOPPED, HOLD ENDED** with a
note that the motor may run again. If the hold was ended in a way the page cannot date (no reading
after the stop), the button shows STOPPED with a note that plugins may take the motor again.

What it cannot do:

- **When the page is not connected it cannot stop anything.** The button then says so: use the
  STOP button on the device.
- The device runs one WebSocket command at a time, for every connection. A STOP that arrives while
  the device is busy runs right after: opening or closing a recording on a slow card (about a
  second, at most 3 seconds), a settings save (`configSave`, at most 4 seconds), or a browser
  loading this page (about 2 seconds at most once its request has arrived; several loads in a row
  add up). Commands from other pages or apps are not run in arrival order after such a wait, so a
  speed another client set just before your STOP can run after it and end the hold
  (doc/WebSocket.md, "stop").
- With older firmware (`setMotor 0`) a plugin can take control back, and an automatic step already
  under way can write its speed just after it. The resends and the check above catch the second; a
  plugin that keeps taking control back is shown as not confirmed.

## Developing

The page is in `web/ui/src`: `index.html`, `style.css` and plain JavaScript in `js/` (no
framework, no build tools beyond Python). `web/ui/build_page.py` joins and minifies them into one
gzipped page; every firmware build runs it (`bin/pio/web_ui.py`) and embeds the result, so the
build needs nothing but Python. The build fails if the page grows beyond 60 KB gzipped (it is about
30 KB).

```
python3 web/ui/build_page.py                 # build into web/ui/build (sizes printed)
python3 web/ui/build_page.py --out /tmp/ui   # build elsewhere
python3 web/ui/build_page.py --dev           # development build, into web/ui/build-dev
```

**The page always connects to the device it came from** (`ws://` or `wss://` plus its own address
and `/`). Development-only code is kept between `// @dev-begin` and `// @dev-end` lines in the
JavaScript; only `--dev` keeps it, and the firmware build never passes it. There is one such block:
`?ws=<address>` points a page opened from `localhost` at another device or mock. It must never
reach the firmware: a link with `?ws=` could otherwise point the page at any server, which could
show the motor as stopped while it runs, swallow STOP, and receive plugin uploads. `build_page.py`
fails the build if the production page reads the URL at all (`location.search`, `location.href`,
`URLSearchParams`, a `ws` parameter) or still has a dev marker (`PROD_FORBIDDEN`). To change pages,
use `location.hash`.

**Without a device:** `web/ui/dev/mock_device.py` is a pretend device (needs the Python package
`websockets`, version 13 or later). It serves the page from `web/ui/src`, rebuilt on every load (the
development build; `--prod` serves the firmware's), at `/` like the device, and
answers the WebSocket commands the page uses, with the device's refusals, from a settings schema
taken from the firmware (`web/ui/dev/fixtures/device.json`). A simulated session makes readings,
denials and events.

```
python3 web/ui/dev/mock_device.py --port 8080    # then open http://127.0.0.1:8080/
```

Test hooks (plain GET, answering JSON) set its state: `/_mock/set?mode=auto`, `?sd=0` (no card),
`?lock=1`, `?slowcard=1`, `?slowlog=30` (ms per download or upload piece), `?corrupt=2` (bad pieces),
`?race=1` and `?retake=1` (the two `setMotor 0` STOP cases above; with `stop` neither happens, as on
the device), `?nostop=1` (firmware before `stop`), `?button=1` (a device button press: ends a
stop's hold), `?knob=1` (a turn of the knob: ends the hold and, in manual mode, moves the motor by
`delta`, default 10), `?time_valid=0`, `?fail_next=<code>`;
`/_mock/drop` and `/_mock/down?s=5` drop the connections; `/_mock/log` lists the commands received.

**On a device, without flashing:** copy the built `web/ui/build/index.html.gz` to the SD card as
`www/index.html.gz` and restart the device: it looks for the file once, at start-up. It then serves
it instead of the built-in page while the card is free (no session, no recording, no update);
otherwise, or when the file is not gzip, it serves the built-in one, at the same `/`. Remove the
file and restart to go back. This is a development aid only: the file is read on the web server's
task without the lock that keeps the card from holding up the screen, so a page load from the card
can delay the control loop's screen updates. Without the file, a page load never touches the card. To try a page against a device without copying
it, open the mock's development build with `http://127.0.0.1:8080/?ws=<device address>`.

The firmware side is `src/system/web_ui.c`. It has no route of its own: the WebSocket handler at `/`
(`src/system/websocket_handler.c`) gets every request for `/`, and hands a plain GET (a connection
that is not a WebSocket) to `web_ui_send_page` (the decision is `web_ui_route`, unit-tested). With
ESP-IDF 4.4 and 5.x that handler is also called with GET right after the server has answered a
WebSocket upgrade; by then the connection is a WebSocket, so it gets nothing more. The comment
there names the IDF lines this rests on; check them again on an IDF upgrade. The page goes from
flash a slice at a time (no heap buffer), with `Content-Encoding: gzip`, `Cache-Control: no-cache`
and an `ETag` made of the firmware version and the page's CRC-32, so a browser gets
`304 Not Modified` until the page changes. It runs on the web server task, like every WebSocket
command; nothing touches the control loop.

Time: while the server sends the page it runs no WebSocket command from any client, `stop`
included, so a page load is cut off 2 seconds after its request has arrived (`WEB_UI_DEADLINE_MS`),
whatever the browser does: one that reads slowly, stops reading, or vanishes. (Reading the request
itself is the server's: it waits up to 5 seconds for each piece of a request that arrives in part,
as for any connection.) The response (head included, with
`Content-Length`; no chunked encoding) is written by `web_ui.c` itself, 2 KB at a time, each write
only once `select()` reports room for all of it, waiting at most until the deadline; lwIP reports
room only while more than its low-water mark (about 2.9 KB) of the send buffer is free, so the write
then never blocks. A normal load takes 0.1-0.3 s. The one case beyond 2 s is lwIP failing to
allocate a segment (the heap exhausted): a write then waits inside lwIP until the connection's send
timeout (0.5 s, checked on an ACK or lwIP's 1 s poll), so up to about 1.5 s more, and the same for
the FIN. `httpd_resp_send_chunk` is not used: it loops until every byte is out, each `send()`
blocking up to the server's 3 s send timeout, with no bound overall.

Memory: the page needs no buffer of its own, but lwIP copies it into the connection's send queue
and the Wi-Fi driver copies each segment again until it is sent. The server turns Nagle's algorithm
off for every connection (for the WebSocket), and with it off each small write (then the chunked
framing) left as a segment of its own, each holding a full 1.5 KB block: a page load took 26-28 KB
of heap for about 0.2 s, and the free heap fell to 9.5 KB in a test with a recording and a 10 Hz
readings stream. The page's connection now turns Nagle's algorithm back on (it closes after the
response, so nothing else is affected): about 5 full segments plus the driver's copies, 11-15 KB
measured, which is bounded by lwIP's 5.7 KB send buffer rather than by the page's size. In the same
test the lowest free heap was 25-27 KB.

## Notes for restyling

The structure and behaviour are meant to stay; the look is meant to change.

- Colours, sizes and fonts are CSS variables at the top of `style.css` (`--bg`, `--card`,
  `--accent`, `--danger`, the chart colours `--c-*`, `--stop-h`, `--nav-h`, `--tap`). Dark is the
  default; a `prefers-color-scheme: light` rule overrides some of them when the phone or computer
  is set to light. Keep following that setting.
- Elements are built in JavaScript with `h('tag.class', attrs, ...children)` (`js/util.js`); each
  page is one object in its own file with `build` and `show`. Classes are plain and few (`card`,
  `row`, `field`, `badge`, `banner`, `seg`, `stat`).
- Ideas: a calmer Live hero (a gauge or a ring for arousal against the limit); denial marks in the
  recording chart are dense on long sessions (group them); the Settings page is long on a phone
  (a sticky group index); show the restart banner when scrolled down; an icon set with one stroke
  weight; a larger motor slider thumb; the STOP states could use motion as well as colour.
