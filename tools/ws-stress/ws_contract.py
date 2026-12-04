#!/usr/bin/env python3
"""
WebSocket API contract test: makes sure a firmware build still answers every existing command in
a shape older clients understand.

The golden file stores only the *shape* of each reply (keys and JSON types, never values), so it
holds no device data. Additions are allowed; a key that disappears or changes type is a failure.

Only side-effect-free commands are sent: nothing here moves the motor, changes settings or mode,
restarts the device or touches files (the feature checks below say where they do).

  Record a baseline (run against the firmware you want to stay compatible with):
    python ws_contract.py <device-ip> --record golden/v1.json
  Check a new build against it:
    python ws_contract.py <device-ip> --check golden/v1.json
  Readings-rate check (new firmware with streamReadings {"hz": N}):
    python ws_contract.py <device-ip> --rates
  Mark command check (firmware with the "mark" feature). The one check here with a side effect:
  if an SD-card recording is running, it writes mark7, mark8 and mark9 into it.
    python ws_contract.py <device-ip> --marks
  Limits check (firmware that reports maxDepth in info): nesting, invalid JSON, frame size.
    python ws_contract.py <device-ip> --limits
  Readings check (firmware with the "readingsFull" feature): the fields that tell which control
  sample a frame is and what a recording row holds. Read-only; run it during a session to have
  denials checked too.
    python ws_contract.py <device-ip> --readings
  Plugin install check (firmware with the "pluginInstall" feature): what the device refuses.
  No upload is completed, so no plugin is installed; it leaves the empty folder
  /plugins/ws-contract-test on the card. Run it in manual mode with the motor off: otherwise it
  only checks that the device refuses.
    python ws_contract.py <device-ip> --plugin-install
  Recording download check (firmware with the "logGet" feature). Read-only. In manual mode with
  the motor off and no recording running it reads the smallest recording on the card twice and
  compares; otherwise it only checks that the device refuses.
    python ws_contract.py <device-ip> --logs
  Remote console check (firmware with the "serialCmd" feature). Read-only: it checks that the
  Remote Console setting cannot be changed over the WebSocket, and then either that serialCmd is
  refused (setting off, the default) or, with the setting turned on at the device, that the
  read-only commands answer, that the Wi-Fi password is not in their output and that every
  other console command is refused. It reports the least free stack a command left.
    python ws_contract.py <device-ip> --serial
  Recording control check (firmware with the "recordingControl" feature). Side effect: unless a
  recording is already running (then it only checks that a start changes nothing), it starts a
  recording, checks getState and logList, writes mark9 into it, stops it and checks that a second
  stop changes nothing: one short recording file is left on the card. A stop whose reply says
  "saving" (a slow card) is followed until logList shows the file closed. With no SD card it checks
  that the start is refused with no_sd.
    python ws_contract.py <device-ip> --recording
  Setting schema check (firmware with the "configSchema" feature): every setting of configList is
  described, and its current value fits the description. With "configRestart": the settings read
  only at start-up are marked restart, and resending the current hostname asks for no restart.
    python ws_contract.py <device-ip> --schema
  Connections and plugin removal check (firmware with "clientList" and "pluginRemove"): opens a
  second connection and finds it in clientList and the getState counts; then checks what
  pluginRemove refuses. No plugin is removed (it asks for one that is not on the card).
    python ws_contract.py <device-ip> --clients
  Settings file, clock and restart check (firmware with "configSave", "timeQuery" and
  "restartReply"): time and getState.sdCard; configLoad is gone; configSave writes the settings
  file (side effect: config.json is rewritten with the same settings, the old one becomes
  config.json.bak). restart: during a session (automatic or plugin mode, or the motor on) it checks
  that restart is refused; otherwise it restarts the device only with --restart, and then waits for
  it to come back.
    python ws_contract.py <device-ip> --system [--restart]
  getState diagnostics check (2.1.1-dev.15): the health fields have the documented types and sane
  values, also asked from three connections at once. Read-only, unless --reset-gap: then it
  also checks resetControlGap, which starts the longest-control-gap figure afresh.
    python ws_contract.py <device-ip> --diag [--reset-gap]
"""

import argparse
import asyncio
import base64
import json
import sys
import time
import zlib

import websockets

# Each probe: name -> raw text frame. Replies are matched by top-level key.
PROBES = {
    "info": {"info": {"nonce": 11}},
    "configList": {"configList": {"nonce": 12}},
    "getState": {"getState": {"nonce": 13}},
    "pluginList": {"pluginList": {"nonce": 14}},
    "getDevices": {"getDevices": {"nonce": 15}},
    "unknown": {"noSuchCommand": {"nonce": 16}},
}


def shape(value):
    """JSON value -> type tree (dict keys kept, arrays reduced to the first element's shape)."""
    if isinstance(value, dict):
        return {k: shape(v) for k, v in sorted(value.items())}
    if isinstance(value, list):
        return [shape(value[0])] if value else []
    if isinstance(value, bool):
        return "bool"
    if isinstance(value, (int, float)):
        return "number"
    if value is None:
        return "null"
    return "string"


# Fields documented as "<type> or null": null in one snapshot and a value in another is no change.
NULLABLE = {
    "getState.wifiRssi", "getState.recordingName", "getState.recordingElapsedMs",
    "getState.stacks.main", "getState.stacks.plugin", "getState.stacks.httpd",
}


def compare(golden, actual, path, problems, additions):
    if isinstance(golden, dict):
        if not isinstance(actual, dict):
            problems.append(f"{path}: was object, now {type(actual).__name__}")
            return
        for k, g in golden.items():
            if k not in actual:
                problems.append(f"{path}.{k}: missing")
            else:
                compare(g, actual[k], f"{path}.{k}", problems, additions)
        for k in actual:
            if k not in golden:
                additions.append(f"{path}.{k}")
    elif isinstance(golden, list):
        if not isinstance(actual, list):
            problems.append(f"{path}: was array, now {actual!r}")
        elif golden and actual:
            compare(golden[0], actual[0], f"{path}[0]", problems, additions)
    elif golden != actual and not (path in NULLABLE and "null" in (golden, actual)):
        problems.append(f"{path}: was {golden}, now {actual}")


async def recv_until(ws, key, timeout=5.0):
    """Return the first message containing `key`, skipping broadcasts."""
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(f"no reply containing {key!r}")
        msg = json.loads(await asyncio.wait_for(ws.recv(), remaining))
        if key in msg:
            return msg


async def collect(ws, seconds):
    """Collect all messages for `seconds`."""
    out = []
    deadline = time.monotonic() + seconds
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return out
        try:
            out.append(json.loads(await asyncio.wait_for(ws.recv(), remaining)))
        except asyncio.TimeoutError:
            return out


async def drain(ws):
    """Discard messages already buffered on the client side."""
    await collect(ws, 0.05)


def device_hz(readings):
    """Rate from the device's own timestamps, immune to client-side buffering."""
    if len(readings) < 3:
        return 0.0
    span = readings[-1]["millis"] - readings[0]["millis"]
    return round((len(readings) - 1) * 1000.0 / span, 1) if span > 0 else 0.0


async def snapshot(url):
    result = {}
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        for name, frame in PROBES.items():
            await ws.send(json.dumps(frame))
            key = next(iter(frame))
            msg = await recv_until(ws, key)
            result[name] = shape(msg[key])

        # Malformed JSON: top-level error object.
        await ws.send("{not json")
        msg = await recv_until(ws, "error")
        result["parseError"] = shape(msg)

        # Readings stream at the default rate, then stop.
        await ws.send(json.dumps({"streamReadings": True}))
        msgs = await collect(ws, 3.0)
        readings = [m["readings"] for m in msgs if "readings" in m]
        if not readings:
            raise RuntimeError("no readings after streamReadings: true")
        result["readings"] = shape(readings[-1])
        result["_readingsHz"] = device_hz(readings)

        # Frames already in flight when the stop is processed may still arrive; wait, drop them,
        # then require silence.
        # Use an info request as a barrier: replies are in order, so once it is answered the stop
        # has been processed and anything still arriving was sent after it.
        await ws.send(json.dumps({"streamReadings": False}))
        await ws.send(json.dumps({"info": {"nonce": 99}}))
        await recv_until(ws, "info")
        await asyncio.sleep(0.3)  # frames already queued on the httpd task before the stop
        await drain(ws)
        msgs = await collect(ws, 1.5)
        result["_readingsAfterStop"] = sum(1 for m in msgs if "readings" in m)
    return result


async def rates(url):
    ok = True
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        await ws.send(json.dumps({"info": {}}))
        info = (await recv_until(ws, "info"))["info"]
        print(f"fw {info.get('fwVersion')} apiLevel {info.get('apiLevel')} "
              f"features {info.get('features')}")
        for req, lo, hi in ((None, 12, 17), (5, 4, 6), (10, 8.5, 11), (30, 24, 34), (50, 24, 40)):
            arg = True if req is None else {"hz": req, "nonce": 7}
            await ws.send(json.dumps({"streamReadings": arg}))
            reply = None
            if req is not None:
                reply = (await recv_until(ws, "streamReadings"))["streamReadings"]
            await asyncio.sleep(0.5)  # settle at the new rate
            await drain(ws)
            msgs = await collect(ws, 4.0)
            hz = device_hz([m["readings"] for m in msgs if "readings" in m])
            good = lo <= hz <= hi
            ok &= good
            print(f"  request {req or 'true':>4}: {hz:5.1f} Hz (expect {lo}-{hi}) "
                  f"reply {reply} {'OK' if good else 'FAIL'}")
        await ws.send(json.dumps({"streamReadings": {"hz": "fast"}}))
        reply = (await recv_until(ws, "streamReadings"))["streamReadings"]
        good = reply.get("code") == "invalid_argument"
        ok &= good
        print(f"  bad hz type -> {reply} {'OK' if good else 'FAIL'}")
        await ws.send(json.dumps({"streamReadings": False}))
    return ok


async def marks(url):
    ok = True

    def check(label, good, got):
        nonlocal ok
        ok &= bool(good)
        print(f"  {label}: {got} {'OK' if good else 'FAIL'}")

    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        await ws.send(json.dumps({"info": {}}))
        info = (await recv_until(ws, "info"))["info"]
        check("info.features has mark", "mark" in info.get("features", []), info.get("features"))
        await ws.send(json.dumps({"getState": {}}))
        recording = (await recv_until(ws, "getState"))["getState"].get("recording")
        print(f"  recording running: {recording}")

        await ws.send(json.dumps({"streamEvents": True}))
        # (request value, mark number expected in the reply)
        for value, want in (({"id": 9, "nonce": 21}, 9), (8, 8), ({"nonce": 22}, 1), (True, 1),
                            (7, 7)):
            if want == 1 and recording:
                print(f"  {value!r}: skipped (would write mark1, the knob's mark, into the "
                      f"running recording)")
                continue
            await ws.send(json.dumps({"mark": value}))
            # The reply, and the same mark as an event to this client too, in either order.
            reply = event = None
            deadline = time.monotonic() + 5.0
            while (reply is None or event is None) and time.monotonic() < deadline:
                try:
                    msg = json.loads(await asyncio.wait_for(ws.recv(), deadline - time.monotonic()))
                except asyncio.TimeoutError:
                    break
                if "mark" in msg:
                    reply = msg["mark"]
                if msg.get("event", {}).get("name") == "mark":
                    event = msg["event"]
            reply, event = reply or {}, event or {}
            good = (reply.get("id") == want and reply.get("recording") is recording
                    and "code" not in reply)
            if isinstance(value, dict) and "nonce" in value:
                good = good and reply.get("nonce") == value["nonce"]
            check(f"mark {value!r}", good, reply)
            good = (event.get("name") == "mark" and event.get("value") == want
                    and event.get("recording") is recording
                    and isinstance(event.get("millis"), (int, float)))
            check("  event", good, event)

        for bad in (0, 10, -1, 1.5, "2", False, [1], {"id": "2"}, {"id": 0}):
            await ws.send(json.dumps({"mark": bad}))
            reply = (await recv_until(ws, "mark"))["mark"]
            check(f"mark {bad!r} refused", reply.get("code") == "invalid_argument"
                  and "recording" not in reply, reply)
        # A refused mark sends no event.
        await ws.send(json.dumps({"info": {"nonce": 98}}))
        await recv_until(ws, "info")
        late = [m["event"] for m in await collect(ws, 0.5)
                if m.get("event", {}).get("name") == "mark"]
        check("no event for refused marks", not late, late)
        await ws.send(json.dumps({"streamEvents": False}))
    return ok


class Checks:
    """Collects pass/fail lines for one of the feature checks."""

    def __init__(self):
        self.ok = True

    def __call__(self, label, good, got=""):
        self.ok &= bool(good)
        text = got if isinstance(got, str) else json.dumps(got)
        if len(text) > 160:
            text = text[:160] + "..."
        print(f"  {label}: {text} {'OK' if good else 'FAIL'}")
        return bool(good)


async def ask(ws, command, args=None, timeout=5.0):
    """Send one command and return its reply object (the value under the command's name)."""
    await ws.send(json.dumps({command: {} if args is None else args}))
    return (await recv_until(ws, command, timeout))[command]


async def limits(url):
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        max_frame, max_depth = info.get("maxFrame"), info.get("maxDepth")
        print(f"fw {info.get('fwVersion')} maxFrame {max_frame} maxDepth {max_depth}")
        if not isinstance(max_depth, int):
            # Without the check a deeply nested frame can overflow the server task's stack.
            print("  no maxDepth in info: this firmware has no nesting limit, not probing it")
            return False

        def nested(levels):
            # {"noSuchCommand": [[...1...]]}: the object is the first level.
            return '{"noSuchCommand":' + "[" * (levels - 1) + "1" + "]" * (levels - 1) + "}"

        await ws.send(nested(max_depth))
        reply = await recv_until(ws, "noSuchCommand")
        check(f"{max_depth} levels are parsed",
              reply["noSuchCommand"].get("code") == "unknown_command", reply)

        for levels in (max_depth + 1, 200):
            await ws.send(nested(levels))
            reply = await recv_until(ws, "code")
            check(f"{levels} levels are refused", reply.get("code") == "nesting_too_deep", reply)

        await ws.send("[" * max_frame)
        reply = await recv_until(ws, "code")
        check(f"{max_frame} open brackets are refused",
              reply.get("code") == "nesting_too_deep", reply)

        await ws.send(json.dumps({"noSuchCommand": {"text": "[{" * 100, "nonce": 5}}))
        reply = (await recv_until(ws, "noSuchCommand"))["noSuchCommand"]
        check("brackets inside a string do not count",
              reply.get("code") == "unknown_command" and reply.get("nonce") == 5, reply)

        for bad in ('{"info":', '{"info":[}}', "not json", '{"info" {}}'):
            await ws.send(bad)
            reply = await recv_until(ws, "code")
            check(f"invalid JSON {bad!r}", reply.get("code") == "parse_error", reply)

        reply = await ask(ws, "info", {"nonce": 77})
        check("the connection is still usable", reply.get("nonce") == 77, reply.get("nonce"))

        # A frame of exactly maxFrame bytes is accepted; one byte more closes the connection.
        pad = max_frame - len(json.dumps({"noSuchCommand": {"pad": "", "nonce": 6}}))
        frame = json.dumps({"noSuchCommand": {"pad": "x" * pad, "nonce": 6}})
        await ws.send(frame)
        reply = (await recv_until(ws, "noSuchCommand"))["noSuchCommand"]
        check(f"a frame of {len(frame)} bytes is accepted",
              len(frame) == max_frame and reply.get("nonce") == 6, reply)

        await ws.send(json.dumps({"noSuchCommand": {"pad": "x" * (pad + 1), "nonce": 6}}))
        reply = await recv_until(ws, "code")
        check(f"a frame of {max_frame + 1} bytes is refused",
              reply.get("code") == "frame_too_large", reply)
        try:
            await asyncio.wait_for(ws.wait_closed(), 5)
            closed = True
        except asyncio.TimeoutError:
            closed = False
        check("and the connection is closed", closed, str(closed))

    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        reply = await ask(ws, "info", {"nonce": 78})
        check("a new connection works", reply.get("nonce") == 78, reply.get("nonce"))
    return check.ok


async def readings(url, seconds=5.0):
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        features = info.get("features", [])
        if not check("info.features has readingsFull and denialReason",
                     "readingsFull" in features and "denialReason" in features, features):
            return False
        config = await ask(ws, "configList")

        await ws.send(json.dumps({"streamEvents": True}))
        await ws.send(json.dumps({"streamReadings": {"hz": 50}}))
        await recv_until(ws, "streamReadings")
        frames, events, sizes = [], [], []
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                text = await asyncio.wait_for(ws.recv(), deadline - time.monotonic())
            except asyncio.TimeoutError:
                break
            msg = json.loads(text)
            if "readings" in msg:
                frames.append(msg["readings"])
                sizes.append(len(text.encode()))
            elif "event" in msg:
                events.append(msg["event"])
        await ws.send(json.dumps({"streamReadings": False}))
        await ws.send(json.dumps({"streamEvents": False}))

    if not check("readings arrive", len(frames) >= 10, len(frames)):
        return False

    def whole(v, lo, hi):
        return isinstance(v, int) and not isinstance(v, bool) and lo <= v <= hi

    old = ("pressure", "pavg", "motor", "arousal", "denials", "millis", "runMode", "detectState",
           "detectBaseline", "detectPeakCount", "detectSustainedMs", "detectLastIntervalMs")
    bad = []
    for n, r in enumerate(frames):
        problems = [k for k in old if k not in r]
        if not whole(r.get("threshold"), 10, 2**31):
            problems.append("threshold")
        if r.get("detectMode") not in ("R", "S"):
            problems.append("detectMode")
        if not whole(r.get("seq"), 1, 2**32 - 1):
            problems.append("seq")
        if not whole(r.get("sampleMs"), 0, 2**32 - 1):
            problems.append("sampleMs")
        if r.get("ctl") not in ("running", "cooldown", "resuming"):
            problems.append("ctl")
        if not whole(r.get("ctlLeftMs"), 0, 2**32 - 1):
            problems.append("ctlLeftMs")
        if not whole(r.get("trough"), 0, 65535):
            problems.append("trough")
        if problems:
            bad.append((n, problems, r))
    if not check("every frame has the old fields and threshold, detectMode, seq, sampleMs, ctl, "
                 "ctlLeftMs, trough", not bad, bad[:2] or f"{len(frames)} frames"):
        return False

    # seq and sampleMs name the same sample: both move forward together, or neither does.
    pairs = [(r["seq"], r["sampleMs"]) for r in frames]
    steps = list(zip(pairs, pairs[1:]))
    wrong = [(a, b) for a, b in steps if (b[0] > a[0]) != (b[1] > a[1]) or b[0] < a[0]]
    check("seq and sampleMs advance together and never go back", not wrong, wrong[:3] or "ok")
    repeats = sum(1 for a, b in steps if a == b)
    skipped = sum(b[0] - a[0] - 1 for a, b in steps if b[0] > a[0])
    late = [r for r in frames if not 0 <= r["millis"] - r["sampleMs"] < 2000]
    check("millis (send time) is at or just after sampleMs", not late,
          late[:2] or f"at most {max(r['millis'] - r['sampleMs'] for r in frames)} ms after")
    gaps = sorted(b[1] - a[1] for a, b in steps if b[0] == a[0] + 1)
    print(f"  {len(frames)} frames in {seconds:.0f} s, {skipped} samples not received, {repeats} "
          f"frames repeating a sample, median sample spacing "
          f"{gaps[len(gaps) // 2] if gaps else '?'} ms, {sum(sizes) // len(sizes)} bytes a frame")

    wrong = [r for r in frames if r["ctlLeftMs"] and
             (r["ctl"] != "cooldown" or r["runMode"] != "AUTOMAITC_CONTROL")]
    check("ctlLeftMs is 0 outside an automatic-mode cooldown", not wrong, wrong[:2] or "ok")
    cooldown = [r["ctlLeftMs"] for r in frames if r["ctl"] == "cooldown"
                and r["runMode"] == "AUTOMAITC_CONTROL"]
    if cooldown:
        longest = config.get("cooldown_delay_ms", 0) + max(0, config.get("cooldown_random_ms", 0))
        check("ctlLeftMs in a cooldown is at most the cooldown and its random extra",
              max(cooldown) <= longest, f"{max(cooldown)} of at most {longest}")
    else:
        print("  no cooldown during the check: ctlLeftMs seen only as 0")
    manual = [r for r in frames if r["runMode"] == "MANUAL_CONTROL"]
    if manual:
        # No plugin offset applies in manual mode. The knob can change the limit meanwhile.
        want = config.get("sensitivity_threshold")
        same = sum(1 for r in manual if r["threshold"] == want)
        check("threshold is sensitivity_threshold in manual mode", same >= len(manual) * 0.8,
              f"{same} of {len(manual)} frames equal {want}")
    denials = [e for e in events if e.get("name") == "orgasm_denial"]
    if denials:
        wrong = [e for e in denials if e.get("reason") not in ("limit", "earlyStop")]
        check(f"{len(denials)} denial event(s) carry a reason", not wrong,
              wrong[:2] or sorted({e["reason"] for e in denials}))
    else:
        print("  no denial during the check: the event's reason was not checked")
    return check.ok


async def plugin_install(url):
    check = Checks()
    name = "ws-contract-test"
    good = json.dumps({"name": name, "version": "0.0.1", "type": "feature", "events": {}}).encode()

    def b64(data):
        return base64.b64encode(data).decode()

    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        if not check("info.features has pluginInstall",
                     "pluginInstall" in info.get("features", []), info.get("features")):
            return False
        before = await ask(ws, "pluginList")

        async def send(args):
            return await ask(ws, "pluginInstall", args)

        async def begin(data, **more):
            reply = await send({"name": name, "size": len(data), **more})
            check(f"an upload of {len(data)} bytes begins",
                  reply.get("next") == 0 and reply.get("chunk", 0) >= 1024 and
                  reply.get("replaces") is False, reply)
            return reply.get("chunk", 2048)

        state = await ask(ws, "getState")
        if state.get("runMode") != "MANUAL_CONTROL" or state.get("motor", 0) > 0:
            reply = await send({"name": name, "size": len(good)})
            check(f"refused in {state.get('runMode')} with the motor at {state.get('motor')}",
                  reply.get("code") == "session_active", reply)
            reply = await send({"name": name, "offset": 0, "data": b64(good)})
            check("and so is a chunk", reply.get("code") == "session_active", reply)
            print("  the rest needs manual mode and the motor off")
            return check.ok

        for bad in ("", "../config", "a/b", "a.json", ".hidden", "x" * 33, "sp ace", 7, None):
            reply = await send({"name": bad, "size": 10})
            check(f"name {bad!r} is refused", reply.get("code") == "invalid_argument",
                  reply.get("code"))
        for bad in (0, -1, 1.5, "10", None, 2**32):
            reply = await send({"name": name, "size": bad})
            check(f"size {bad!r} is refused", reply.get("code") == "invalid_argument",
                  reply.get("code"))
        reply = await send({"name": name, "size": 10, "crc32": -1})
        check("a crc32 below 0 is refused", reply.get("code") == "invalid_argument", reply)
        reply = await send({"name": name, "size": 10_000_000})
        largest = reply.get("maxSize")
        check("a size above the limit is refused, and the limit is given",
              reply.get("code") == "too_large" and isinstance(largest, int), reply)
        if isinstance(largest, int):
            reply = await send({"name": name, "size": largest + 1})
            check(f"{largest + 1} bytes are refused", reply.get("code") == "too_large", reply)

        await send({"name": name, "abort": True})
        reply = await send({"name": name, "offset": 0, "data": b64(good)})
        check("a chunk without an upload begun is refused", reply.get("code") == "no_upload", reply)

        chunk = await begin(good)
        reply = await send({"name": name, "offset": 5, "data": b64(good[5:])})
        check("a chunk at the wrong offset is refused, and the right one is given",
              reply.get("code") == "bad_offset" and reply.get("next") == 0, reply)
        for bad in ("not base64!", "QUJD\nQUJD", "QUJ", "", 5):
            reply = await send({"name": name, "offset": 0, "data": bad})
            check(f"data {bad!r} is refused", reply.get("code") == "invalid_argument", reply)
        reply = await send({"name": name, "offset": 0, "data": b64(b"x" * (chunk + 1))})
        check(f"a chunk of {chunk + 1} bytes is refused", "code" in reply, reply)
        reply = await send({"name": "another-name", "offset": 0, "data": b64(good)})
        check("a chunk for another name is refused", reply.get("code") == "no_upload", reply)
        reply = await send({"name": name, "offset": 0, "data": b64(good[:10])})
        check("a first chunk is accepted", reply.get("next") == 10 and "code" not in reply, reply)
        reply = await send({"name": name, "offset": 0, "data": b64(good[:10])})
        check("the same chunk again is refused", reply.get("code") == "bad_offset" and
              reply.get("next") == 10, reply)
        reply = await send({"name": name, "offset": 10, "data": b64(good[10:] + b" ")})
        check("more data than announced is refused", reply.get("code") == "invalid_argument" and
              reply.get("next") == 10, reply)
        reply = await send({"name": name, "abort": True})
        check("the upload can be abandoned", reply.get("aborted") is True, reply)
        reply = await send({"name": name, "abort": True})
        check("abandoning nothing is not an error", reply.get("aborted") is False, reply)
        reply = await send({"name": name, "offset": 10, "data": b64(good[10:])})
        check("and nothing can be added to it", reply.get("code") == "no_upload", reply)

        deep = (b'{"name":"' + name.encode() + b'","a":' + b"[" * 40 + b"]" * 40 + b"}")
        cases = (
            ("an array", b'["name", "ws-contract-test"]', "invalid_json", {}),
            ("text cut short", good[:-1], "invalid_json", {}),
            ("a number that is none", good[:-1] + b',"n":1.}', "invalid_json", {}),
            ("text after the object", good + b"x", "invalid_json", {}),
            ("40 levels of nesting", deep, "invalid_json", {}),
            ("a wrong checksum", good, "crc_mismatch", {"crc32": zlib.crc32(good) ^ 1}),
            ("another plugin's name", good.replace(b"ws-contract-test", b"something-else"),
             "name_mismatch", {}),
            ("no name", b'{"version":"1.0.0","events":{}}', "name_mismatch", {}),
        )
        for label, data, code, more in cases:
            await begin(data, **more)
            reply = await send({"name": name, "offset": 0, "data": b64(data)})
            check(f"{label} is refused", reply.get("code") == code and
                  not reply.get("installed"), reply)
            reply = await send({"name": name, "offset": 0, "data": b64(data)})
            check("and the upload is over", reply.get("code") == "no_upload", reply.get("code"))

        after = await ask(ws, "pluginList")
        check("pluginList is as before", after == before, f"{len(after.get('plugins', []))} plugins")
        reply = await ask(ws, "info", {"nonce": 79})
        check("the connection is still usable", reply.get("nonce") == 79, reply.get("nonce"))
    return check.ok


async def logs(url):
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        if not check("info.features has logGet", "logGet" in info.get("features", []),
                     info.get("features")):
            return False

        listed, offset, pages = [], 0, 0
        while offset is not None:
            reply = await ask(ws, "logList", {"offset": offset})
            if not check(f"logList from {offset}", isinstance(reply.get("logs"), list) and
                         reply.get("offset") == offset and reply.get("count") == len(reply["logs"])
                         and (reply.get("next") is None or reply["next"] == offset + reply["count"]),
                         {k: v for k, v in reply.items() if k != "logs"}):
                return False
            listed += reply["logs"]
            offset = reply.get("next")
            pages += 1
        names = [log.get("name") for log in listed]
        bad = [log for log in listed if not (
            isinstance(log.get("name"), str) and log["name"].lower().endswith(".csv") and
            "/" not in log["name"] and isinstance(log.get("size"), int) and log["size"] >= 0)]
        check(f"{len(listed)} recording(s) in {pages} page(s), each with a name and a size",
              not bad and len(set(names)) == len(names), bad[:2] or "ok")
        reply = await ask(ws, "logList", {"offset": len(listed) + 5})
        check("a page past the end is empty", reply.get("logs") == [] and "next" not in reply, reply)
        for bad in (-1, 1.5, "0"):
            reply = await ask(ws, "logList", {"offset": bad})
            check(f"logList offset {bad!r} is refused", reply.get("code") == "invalid_argument",
                  reply.get("code"))
        open_now = [log["name"] for log in listed if log.get("recording")]

        for bad in ("", "config.json", "../config.json", "/config.json", "a/b.csv", "..csv/x",
                    ".csv", "log.csv/", "log .csv", "x" * 70 + ".csv", 5, None):
            reply = await ask(ws, "logGet", {"name": bad})
            check(f"logGet name {bad!r} is refused", reply.get("code") == "invalid_argument" and
                  "data" not in reply, reply.get("code"))

        state = await ask(ws, "getState")
        busy = (state.get("runMode") != "MANUAL_CONTROL" or state.get("motor", 0) > 0
                or state.get("recording") or open_now)
        if busy:
            want = ("session_active" if state.get("runMode") != "MANUAL_CONTROL"
                    or state.get("motor", 0) > 0 else "recording_active")
            name = names[0] if names else "log-none.csv"
            reply = await ask(ws, "logGet", {"name": name})
            check(f"logGet is refused ({state.get('runMode')}, motor {state.get('motor')}, "
                  f"recording {bool(state.get('recording') or open_now)})",
                  reply.get("code") == want and "data" not in reply, reply)
            print("  the rest needs manual mode, the motor off and no recording running")
            return check.ok

        reply = await ask(ws, "logGet", {"name": "log-no-such-recording.csv"})
        check("a recording that is not there", reply.get("code") == "not_found", reply)
        if not listed:
            print("  no recording on the card: nothing to read")
            return check.ok

        # The smallest one that takes several pieces, or else the largest there is.
        log = min(listed, key=lambda item: (item["size"] < 5000, abs(item["size"] - 5000)))
        name, size = log["name"], log["size"]
        for bad in ({"offset": -1}, {"offset": 0.5}, {"length": 0}, {"length": 4097},
                    {"length": "all"}):
            reply = await ask(ws, "logGet", {"name": name, **bad})
            check(f"logGet {bad} is refused", reply.get("code") == "invalid_argument" and
                  "data" not in reply, reply.get("code"))
        reply = await ask(ws, "logGet", {"name": name, "offset": size + 1})
        check("an offset past the end is refused", reply.get("code") == "bad_offset" and
              reply.get("size") == size, reply)
        reply = await ask(ws, "logGet", {"name": name, "offset": size})
        check("the offset at the end gives nothing and says so", reply.get("data") == "" and
              reply.get("eof") is True and reply.get("length") == 0, reply)

        async def read(length):
            data, offset, pieces = b"", 0, 0
            while True:
                args = {"name": name, "offset": offset}
                if length:
                    args["length"] = length
                reply = await ask(ws, "logGet", args)
                piece = base64.b64decode(reply.get("data", "!"), validate=True)
                good = ("code" not in reply and reply.get("size") == size and
                        reply.get("offset") == offset and reply.get("length") == len(piece) and
                        len(piece) <= (length or 2048) and reply.get("crc32") == zlib.crc32(piece)
                        and reply.get("next") == offset + len(piece) and
                        reply.get("eof") == (offset + len(piece) >= size) and
                        (len(piece) > 0 or reply.get("eof")))
                if not good:
                    check(f"piece at {offset}", False, {k: v for k, v in reply.items() if k != "data"})
                    return None
                data += piece
                offset = reply["next"]
                pieces += 1
                if reply["eof"]:
                    return data, pieces

        whole = await read(None)
        if whole is None:
            return False
        check(f"{name} read in {whole[1]} piece(s)", len(whole[0]) == size, f"{len(whole[0])} of {size}")
        if size <= 400_000:
            again = await read(777)
            check("read again in pieces of 777 bytes it is the same",
                  again is not None and again[0] == whole[0], again[1] if again else "failed")
        check("it starts with the recording's column names",
              size == 0 or whole[0].split(b"\n", 1)[0].startswith(b"millis,"),
              whole[0][:60].decode("ascii", "replace"))
        reply = await ask(ws, "info", {"nonce": 80})
        check("the connection is still usable", reply.get("nonce") == 80, reply.get("nonce"))
    return check.ok


# Console commands serialCmd must refuse: everything that changes something, the I2C bus, batch
# files, one-letter aliases, output to a file, paths that leave the card.
SERIAL_REFUSED = (
    "run", "run script.txt", "scan", "read 50 1", "write 50 1", "writestr 50 x", "bus",
    "bus scan", "bus read 50 1", "bus write 50 1 2", "bus writestr 50 hello",
    "rm config.json", "rm -r plugins", "mkdir ws-contract", "mkdir -p a/b", "fput x.txt",
    "fget config.json", "cd plugins", "load app.mpk", "set wifi_on false",
    "config set wifi_on false", "config s wifi_on false", "config save", "config w",
    "config save other.json", "config load config.json", "config o config.json", "config",
    "system", "system restart", "restart", "system color 255 0 0", "system color #ff0000",
    "system screenshot", "system s", "tscode", "? ls", "e hi", "c p", "config p",
    "config g od_mode", "system t", ". script.txt",
    "echo hi > ws-contract.txt", "echo hi >> config.json", "config list > x.json", "ls > x",
    "echo \">\" x", "cat ../config.json", "cat /../x", "ls ..", "ls plugins/../..",
    "cat plugins\\\\..\\\\..\\\\x", "cat -b config.json", "cat -b", "ls -l", "cat", "cat a b",
    "config get", "config get a b", "pwd x", "system tasklist x", "system time x",
    "config list x",
)


async def serial(url):
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        if not check("info.features has serialCmd", "serialCmd" in info.get("features", []),
                     info.get("features")):
            return False

        config = await ask(ws, "configList")
        enabled = config.get("remote_console_enabled")
        if not check("configList has remote_console_enabled", isinstance(enabled, bool), enabled):
            return False
        item = (await ask(ws, "configSchema", {"key": "remote_console_enabled"})).get("items", [{}])
        check("configSchema: a boolean, off by default, localOnly",
              item and item[0].get("type") == "bool" and item[0].get("default") is False
              and item[0].get("localOnly") is True, item[0] if item else item)

        # The setting cannot be changed from here, in either direction and however it is spelled.
        for args in ({"remote_console_enabled": not enabled},
                     {"REMOTE_CONSOLE_ENABLED": not enabled},
                     {"remote_console_enabled": 0 if enabled else 1},
                     {"remote_console_enabled": "false" if enabled else "true"}):
            reply = await ask(ws, "configSet", args)
            check(f"configSet {json.dumps(args)} is refused", reply.get("code") == "local_only",
                  reply)
        after = (await ask(ws, "configList")).get("remote_console_enabled")
        if not check("the setting is as it was", after == enabled, after):
            print("  THE DEVICE'S REMOTE CONSOLE SETTING WAS CHANGED: set it back on the device")
            return False

        if not enabled:
            for line in ("help", "ls", "config list", "system restart", "bus scan", ""):
                reply = await ask(ws, "serialCmd", {"cmd": line, "nonce": 5})
                check(f"off: {line!r} is refused", reply.get("code") == "remote_console_off"
                      and "text" not in reply and reply.get("nonce") == 5, reply)
            reply = await ask(ws, "serialCmd", {})
            check("off: no arguments is refused the same way",
                  reply.get("code") == "remote_console_off", reply)
            print("  Remote Console is off (the default). To check the commands themselves, turn "
                  "it on at the device (Networking > Remote Console) and run this again.")
            return check.ok

        stack = []

        async def run(line):
            reply = await ask(ws, "serialCmd", {"cmd": line, "nonce": 6}, timeout=15.0)
            if isinstance(reply.get("stackFree"), int):
                stack.append((reply["stackFree"], line))
            return reply

        def ran(reply):
            return ("code" not in reply and isinstance(reply.get("text"), str)
                    and isinstance(reply.get("exit"), int) and reply.get("nonce") == 6)

        reply = await run("help")
        check("help lists the console's commands", ran(reply) and "COMMANDS" in reply["text"],
              reply)
        reply = await run("echo one  \"two three\"")
        check("echo prints its words", ran(reply) and reply["text"] == "one\ntwo three\n", reply)
        reply = await run("pwd")
        check("pwd is the card's folder", ran(reply) and reply["text"].startswith("/"), reply)
        reply = await run("system time")
        check("system time", ran(reply) and reply["text"].startswith("Time: "), reply)
        reply = await run("system tasklist")
        check("system tasklist shows tasks and their free stack",
              ran(reply) and "High W" in reply["text"] and "Heap used" in reply["text"], reply)
        if ran(reply):
            print("  " + reply["text"].rstrip().replace("\n", "\n  "))
        reply = await run("config get od_mode")
        check("config get od_mode matches configList", ran(reply) and
              reply["text"].strip() == str(config.get("od_mode")), reply)
        reply = await run("config get wifi_key")
        check("config get wifi_key shows no password", ran(reply) and
              reply["text"].strip() in ("", "********"[:len(reply["text"].strip())]), "shown")
        reply = await run("config get no_such_setting")
        check("an unknown setting fails with exit -1", ran(reply) and reply["exit"] == -1, reply)
        reply = await run("config list")
        listed = None
        if ran(reply) and "{" in reply["text"]:
            try:
                listed = json.loads(reply["text"][reply["text"].index("{"):])
            except ValueError:
                pass
        if check("config list prints the settings", isinstance(listed, dict)
                 and not reply.get("truncated"),
                 f"{len(listed)} settings" if isinstance(listed, dict) else "not JSON"):
            key = listed.get("wifi_key", "")
            check("config list shows no password", key == "*" * len(key) and len(key) <= 8,
                  "shown")
            check("config list agrees with configList", all(
                listed.get(k) == v for k, v in config.items() if k not in ("wifi_key", "_filename")),
                [k for k, v in config.items() if k not in ("wifi_key", "_filename")
                 and listed.get(k) != v][:5])

        sd = (await ask(ws, "getSDStatus")).get("size", 0) > 0
        state = await ask(ws, "getState")
        reply = await run("ls")
        if sd:
            check("ls lists the card", ran(reply) and reply["exit"] == 0
                  and "Directory contents" in reply["text"],
                  f"{reply.get('text', '').count(chr(10))} lines" if ran(reply) else reply)
            reply = await run("cat config.json")
            if state.get("runMode") != "MANUAL_CONTROL" or state.get("motor", 0) > 0:
                check("cat is refused during a session", reply.get("code") == "session_active",
                      reply)
            elif state.get("recording"):
                check("cat is refused while a recording runs",
                      reply.get("code") == "recording_active", reply)
            elif check("cat config.json prints the file", ran(reply) and reply["exit"] == 0,
                       f"{len(reply.get('text', ''))} bytes, exit {reply.get('exit')}"):
                # Whatever the file holds as its password must not be in the output.
                shown = reply["text"].split('"wifi_key"', 1)
                value = shown[1].split('"')[1] if len(shown) == 2 and '"' in shown[1] else ""
                check("cat config.json shows no password", value == "*" * len(value), "shown")
            reply = await run("cat no-such-file.txt")
            check("a missing file fails with exit -1, or is refused in a session",
                  (ran(reply) and reply["exit"] == -1) or reply.get("code") in
                  ("session_active", "recording_active"), reply)
        else:
            check("ls without a card is refused", reply.get("code") == "no_sd", reply)

        allowed = "help, echo, pwd, ls, cat, system tasklist, system time, config list, config get"
        wrong = []
        for line in SERIAL_REFUSED:
            reply = await ask(ws, "serialCmd", {"cmd": line})
            if reply.get("code") != "not_allowed" or "text" in reply or \
                    allowed not in str(reply.get("error")):
                wrong.append((line, reply.get("code")))
        check(f"{len(SERIAL_REFUSED)} other console commands are refused (not_allowed)", not wrong,
              wrong[:5])
        for args in ({}, {"cmd": 5}, {"cmd": ""}, {"cmd": "ls\nrm x"}, {"cmd": "echo " + "x" * 200},
                     {"cmd": "echo " + " ".join(str(i) for i in range(14))}):
            reply = await ask(ws, "serialCmd", args)
            check(f"arguments {str(args)[:40]} are refused", reply.get("code") ==
                  "invalid_argument", reply.get("code"))

        after = await ask(ws, "configList")
        check("no setting changed", after == config,
              [k for k in config if after.get(k) != config[k]][:5])
        if stack:
            low = min(stack)
            check(f"least free stack of a command: {low[0]} bytes ({low[1]})", low[0] >= 1024,
                  low)
        reply = await ask(ws, "info", {"nonce": 81})
        check("the connection is still usable", reply.get("nonce") == 81, reply.get("nonce"))
    return check.ok


async def read_schema(ws, help_texts=True):
    """All of configSchema: (items, replies, bytes of the largest reply)."""
    items, replies, largest, offset = [], 0, 0, 0
    while offset is not None:
        await ws.send(json.dumps({"configSchema": {"offset": offset, "help": help_texts}}))
        deadline = time.monotonic() + 5
        while True:
            text = await asyncio.wait_for(ws.recv(), deadline - time.monotonic())
            if "configSchema" in json.loads(text):
                break
        page = json.loads(text)["configSchema"]
        if "items" not in page or page.get("offset") != offset:
            raise RuntimeError(f"bad configSchema page at {offset}: {text[:200]}")
        replies += 1
        largest = max(largest, len(text.encode()))
        items += page["items"]
        if page.get("count") != len(page["items"]):
            raise RuntimeError(f"count {page.get('count')} but {len(page['items'])} items")
        offset = page.get("next")
        if offset is None and len(items) != page.get("total"):
            raise RuntimeError(f"{len(items)} items but total {page.get('total')}")
    return items, replies, largest


async def schema(url):
    check = Checks()
    types = {"string": str, "int": int, "enum": int, "bool": bool}
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        if not check("info.features has configSchema",
                     "configSchema" in info.get("features", []), info.get("features")):
            return False
        config = await ask(ws, "configList")
        # configList also carries the file name and the config version, which are not settings.
        settings = {k: v for k, v in config.items()
                    if k not in ("_filename", "$version", "nonce")}

        items, replies, largest = await read_schema(ws)
        print(f"  {len(items)} settings in {replies} replies, largest {largest} bytes")
        by_key = {i["key"]: i for i in items}
        # configList leaves out a string setting that has no value (the two SSL file paths).
        unset = [k for k, i in by_key.items() if k not in settings]
        check("every setting is described once, in configList order",
              len(by_key) == len(items) and [k for k in by_key if k in settings] == list(settings)
              and all(by_key[k].get("type") == "string" for k in unset),
              sorted(set(settings) - set(by_key)) or f"same keys, {len(unset)} unset")
        check("replies fit a frame", largest <= info.get("maxFrame", 4096), largest)

        bad = []
        for item in items:
            key, kind = item["key"], item.get("type")
            value = settings.get(key)
            py = types.get(kind)
            if py is None:
                bad.append(f"{key}: type {kind!r}")
                continue
            default = item.get("default", "missing")
            if not (isinstance(default, py) or (kind == "string" and default is None)):
                bad.append(f"{key}: default {default!r} is not {kind}")
            if kind in ("int", "enum") and isinstance(default, bool):
                bad.append(f"{key}: default {default!r} is not a number")
            if key not in settings:
                continue
            if not isinstance(value, py) or (py is int and isinstance(value, bool)):
                bad.append(f"{key}: value {value!r} is not {kind}")
                continue
            if "min" in item and value < item["min"] or "max" in item and value > item["max"]:
                bad.append(f"{key}: value {value} outside {item.get('min')}..{item.get('max')}")
            if "minNonZero" in item and 0 < value < item["minNonZero"]:
                bad.append(f"{key}: value {value} below minNonZero {item['minNonZero']}")
            if "maxLen" in item and len(value.encode()) > item["maxLen"]:
                bad.append(f"{key}: {len(value.encode())} bytes, maxLen {item['maxLen']}")
            if "values" in item and len(item["values"]) != item.get("max", -1) + 1:
                bad.append(f"{key}: {len(item['values'])} names for 0..{item.get('max')}")
        check("types, defaults and current values fit the descriptions", not bad, bad or "all")

        def has(key, **want):
            item = by_key.get(key, {})
            check(f"{key} {want}", all(item.get(k) == v for k, v in want.items()),
                  {k: v for k, v in item.items() if k != "help"})

        has("update_frequency_hz", type="int", min=1, max=100, unit="Hz", default=50)
        has("sensitivity_threshold", min=10, max=65535)
        has("od_rhythmic_min_peaks", min=1, max=8)
        has("calibrate_limit_percent", min=25, max=300, unit="%")
        has("arousal_drift_follow_s", min=0, max=3600, minNonZero=5, unit="s")
        has("od_mode", type="enum", min=0, max=2, values=["auto", "rhythmic", "sustained"])
        has("wifi_on", type="bool")
        has("hostname", type="string", maxLen=63)
        has("wifi_key", type="string", secret=True)
        # Limits that depend on another setting follow its current value.
        has("motor_min_speed", min=0, max=settings.get("motor_max_speed"))
        has("od_rhythmic_interval_max_ms", min=settings.get("od_rhythmic_interval_min_ms"))
        rezero = by_key.get("od_auto_rezero_ms", {})
        check("od_auto_rezero_ms minNonZero is at least 30000",
              rezero.get("minNonZero", 0) >= 30000 and rezero.get("unit") == "ms",
              {k: v for k, v in rezero.items() if k != "help"})
        restart_feature = "configRestart" in info.get("features", [])
        if restart_feature:
            restart = sorted(i["key"] for i in items if i.get("restart"))
            check("settings read only at start-up are marked restart",
                  {"wifi_on", "wifi_ssid", "hostname", "websocket_port", "bt_on"} <= set(restart)
                  and not {"time_zone", "motor_max_speed", "remote_update_url"} & set(restart)
                  and all(i.get("restart") in (None, True) for i in items), restart)
        check("only wifi_key is secret", [i["key"] for i in items if i.get("secret")] == ["wifi_key"],
              [i["key"] for i in items if i.get("secret")])
        with_help = [i["key"] for i in items if i.get("help")]
        check("most settings have a help text", len(with_help) >= 51, len(with_help))

        plain, replies, largest = await read_schema(ws, help_texts=False)
        print(f"  without help: {replies} replies, largest {largest} bytes")
        check("help: false leaves only the help out",
              plain == [{k: v for k, v in i.items() if k != "help"} for i in items],
              len(plain))

        # The password never appears in a schema reply (checked only if one is set and long
        # enough not to match by accident).
        password = settings.get("wifi_key") or ""
        if len(password) >= 8:
            check("the Wi-Fi password is not in the schema", password not in json.dumps(items), "")

        one = await ask(ws, "configSchema", {"key": "motor_max_speed", "nonce": 31})
        check("one setting by key",
              one.get("count") == 1 and one.get("nonce") == 31 and "next" not in one
              and one.get("items") == [by_key.get("motor_max_speed")]
              and one.get("offset") == list(by_key).index("motor_max_speed"), one)
        one = await ask(ws, "configSchema", {"key": "Motor_Max_Speed"})
        check("keys match in any letter case", one.get("count") == 1, one.get("count"))
        end = await ask(ws, "configSchema", {"offset": len(items)})
        check("offset at the end is an empty page",
              end.get("items") == [] and end.get("count") == 0 and "next" not in end, end)
        reply = await ask(ws, "configSchema", {"key": "no_such_setting"})
        check("unknown key", reply.get("code") == "not_found" and "items" not in reply, reply)
        for args in ({"offset": -1}, {"offset": len(items) + 1}, {"offset": 1.5},
                     {"offset": "0"}, {"offset": 1e300}, {"key": 5}, {"help": "yes"},
                     {"offset": None}):
            reply = await ask(ws, "configSchema", args)
            check(f"{args} refused",
                  reply.get("code") == "invalid_argument" and "items" not in reply, reply)
        for args in (None, True, [1], "x", 5):
            await ws.send(json.dumps({"configSchema": args}))
            reply = (await recv_until(ws, "configSchema"))["configSchema"]
            check(f"argument {args!r} means the first page",
                  reply.get("offset") == 0 and reply.get("count", 0) > 0, reply.get("count"))

        # Sending a restart setting's current value is no change: no restart is asked for.
        if restart_feature and isinstance(settings.get("hostname"), str):
            reply = await ask(ws, "configSet", {"hostname": settings["hostname"], "nonce": 32})
            check("configSet with the current hostname needs no restart",
                  reply.get("nonce") == 32 and "restartNeeded" not in reply
                  and "restartKeys" not in reply and "error" not in reply, reply)

        after = await ask(ws, "configList")
        check("asking changed no setting", after == config, "same" if after == config else "differs")
    return check.ok


async def recording(url):
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        info = await ask(ws, "info")
        if not check("info.features has recordingControl",
                     "recordingControl" in info.get("features", []), info.get("features")):
            return False
        before = (await ask(ws, "getState")).get("recording")
        print(f"  recording running: {before}")

        if before:
            reply = await ask(ws, "recordingStart", {"nonce": 31})
            check("start while recording changes nothing", reply.get("recording") is True and
                  "code" not in reply and reply.get("nonce") == 31 and
                  isinstance(reply.get("name"), str), reply)
            return check.ok

        reply = await ask(ws, "recordingStart", {"nonce": 32})
        if reply.get("code") == "no_sd":
            check("no SD card: start refused, not recording", reply.get("recording") is False, reply)
            return check.ok
        name = reply.get("name")
        if reply.get("starting") is True:
            # The card had not opened the file within the reply's wait (up to 1 s): no name yet.
            check("start while opening has no name", reply.get("recording") is True and
                  "code" not in reply and name is None, reply)
            print("  the card was slow: waiting for the file to open")
            for _ in range(20):
                await asyncio.sleep(0.5)
                logs = (await ask(ws, "logList")).get("logs", [])
                open_now = [log["name"] for log in logs if log.get("recording")]
                if open_now:
                    name = open_now[0]
                    break
        if not check("start", reply.get("recording") is True and "code" not in reply and
                     reply.get("nonce") == 32 and isinstance(name, str) and
                     name.endswith(".csv"), reply):
            return False
        reply = await ask(ws, "recordingStart")
        check("second start changes nothing", reply.get("recording") is True and
              reply.get("name") == name and "code" not in reply, reply)
        check("getState says recording", (await ask(ws, "getState")).get("recording") is True)
        logs = (await ask(ws, "logList")).get("logs", [])
        check("logList marks it as being written",
              any(log.get("name") == name and log.get("recording") is True for log in logs), name)
        check("logGet is refused while recording", (await ask(ws, "logGet", {"name": name}))
              .get("code") in ("recording_active", "session_active"))
        check("mark9 goes into it", (await ask(ws, "mark", 9)).get("recording") is True)
        await asyncio.sleep(1.0)

        state = await ask(ws, "getState")
        check("getState has recordingDropped 0", state.get("recordingDropped") == 0,
              state.get("recordingDropped"))
        check("getState has recordingWriterStackMin (opened, so above 0)",
              isinstance(state.get("recordingWriterStackMin"), int) and
              state.get("recordingWriterStackMin") > 0, state.get("recordingWriterStackMin"))
        reply = await ask(ws, "recordingStop", {"nonce": 33})
        check("stop", reply.get("recording") is False and "code" not in reply and
              reply.get("nonce") == 33 and reply.get("name") == name, reply)
        if reply.get("saving") is True:
            # The card had not finished saving within the reply's wait (up to 1 s): no figures.
            check("stop while saving has no dropped or writerStackFree",
                  "dropped" not in reply and "writerStackFree" not in reply, reply)
            print("  the card was slow: waiting for the file to close")
            for _ in range(20):
                await asyncio.sleep(0.5)
                logs = (await ask(ws, "logList")).get("logs", [])
                if not any(log.get("name") == name and log.get("recording") for log in logs):
                    break
            check("the file closes after a stop that replied saving",
                  not any(log.get("name") == name and log.get("recording") for log in logs), name)
        else:
            check("stop: no rows dropped", reply.get("dropped") == 0, reply.get("dropped"))
            stack = reply.get("writerStackFree")
            check("stop: writer stack margin at least 512 bytes",
                  isinstance(stack, int) and stack >= 512, stack)
        reply = await ask(ws, "recordingStop")
        check("second stop changes nothing", reply.get("recording") is False and
              "code" not in reply and "name" not in reply, reply)
        check("getState says not recording",
              (await ask(ws, "getState")).get("recording") is False)
        print(f"  left on the card: {name}")
    return check.ok


async def clients(url):
    check = Checks()
    connect = dict(open_timeout=5, max_size=2**20)
    async with websockets.connect(url, **connect) as ws, websockets.connect(url, **connect) as other:
        features = (await ask(ws, "info")).get("features", [])
        if not check("info.features has clientList and pluginRemove",
                     "clientList" in features and "pluginRemove" in features, features):
            return False

        # The other connection subscribes; info is the barrier (streamEvents has no reply).
        await other.send(json.dumps({"streamReadings": {"hz": 10}, "streamEvents": True}))
        await ask(other, "info")
        entries = (await ask(ws, "clientList")).get("clients", [])
        # Only counts and keys are printed: the entries hold this network's addresses.
        keys = {"id", "ip", "port", "connectedMs", "readingsHz", "events", "readingsDropped"}
        check("every entry has " + ", ".join(sorted(keys)),
              entries and all(keys <= set(e) for e in entries), f"{len(entries)} entries")
        check("exactly one entry is marked you", sum(1 for e in entries if e.get("you")) == 1,
              f"{sum(1 for e in entries if e.get('you'))}")
        ids = [e.get("id") for e in entries]
        check("ids are distinct", len(set(ids)) == len(ids), ids)
        theirs = [e for e in entries if not e.get("you") and e.get("readingsHz") == 10 and
                  e.get("events") is True and "lastCommandAgoMs" in e]
        check("the other connection shows readings at 10 Hz and events", len(theirs) == 1,
              f"{len(theirs)} match")
        state = await ask(ws, "getState")
        counts = {k: state.get(k) for k in ("clients", "readingsSubscribers")}
        check("getState counts both connections and the subscriber",
              (counts["clients"] or 0) >= 2 and (counts["readingsSubscribers"] or 0) >= 1, counts)
        await other.send(json.dumps({"streamReadings": False}))

        for bad in ("", "../config", "a/b", "a.json", ".hidden", "x" * 33, 7, None):
            reply = await ask(ws, "pluginRemove", {"name": bad})
            check(f"pluginRemove name {bad!r} is refused", reply.get("code") == "invalid_argument",
                  reply.get("code"))
        reply = await ask(ws, "pluginRemove", {"name": "ws-contract-no-such-plugin"})
        if state.get("runMode") != "MANUAL_CONTROL" or state.get("motor", 0) > 0:
            check(f"pluginRemove refused in {state.get('runMode')} with the motor at "
                  f"{state.get('motor')}", reply.get("code") == "session_active", reply)
        else:
            check("pluginRemove of a plugin not on the card: not_found",
                  reply.get("code") == "not_found" and reply.get("removed") is False, reply)
    return check.ok


async def system_cmds(url, do_restart):
    import datetime
    import re
    check = Checks()
    async with websockets.connect(url, open_timeout=5, max_size=2**20) as ws:
        features = (await ask(ws, "info")).get("features", [])
        wanted = {"configSave", "timeQuery", "restartReply"}
        if not check("info.features has " + ", ".join(sorted(wanted)), wanted <= set(features),
                     features):
            return False

        t = await ask(ws, "time", {"nonce": 41})
        types = {"time": (int, float), "timeValid": bool, "synced": bool, "timeZone": str,
                 "local": str}
        check("time has time, timeValid, synced, timeZone, local",
              all(isinstance(t.get(k), v) for k, v in types.items()) and t.get("nonce") == 41,
              sorted(t))
        config = await ask(ws, "configList")
        tz = config.get("time_zone")
        check("time.timeZone is the time_zone setting", t.get("timeZone") == tz, t.get("timeZone"))
        iso = t.get("local", "")
        if check("time.local is ISO 8601 with an offset",
                 re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d[+-]\d\d:\d\d", iso), iso):
            at = datetime.datetime.fromisoformat(iso).timestamp()
            check("time.local is the same instant as time", abs(at - t.get("time", 0)) < 1,
                  f"{at} vs {t.get('time')}")
        print(f"  clock valid: {t.get('timeValid')}, synced: {t.get('synced')}")

        reply = await ask(ws, "configLoad", {"nonce": 42})
        check("configLoad is gone: unknown_command", reply.get("code") == "unknown_command", reply)

        state = await ask(ws, "getState")
        sd = (await ask(ws, "getSDStatus")).get("sizeBytes", 0)
        check("getState.sdCard is a boolean matching getSDStatus",
              isinstance(state.get("sdCard"), bool) and state.get("sdCard") == (sd > 0),
              f"sdCard {state.get('sdCard')}, sizeBytes {sd}")
        reply = await ask(ws, "configSave", {"nonce": 43})
        if state.get("sdCard"):
            check("configSave writes the settings file",
                  reply.get("saved") is True and isinstance(reply.get("path"), str) and
                  reply.get("path", "").startswith("/") and
                  config.get("_filename", "").endswith(reply.get("path", "?")) and
                  reply.get("nonce") == 43, reply)
        else:
            check("configSave without a card: no_sd", reply.get("code") == "no_sd", reply)

        session = state.get("runMode") != "MANUAL_CONTROL" or state.get("motor", 0) > 0
        if session:
            reply = await ask(ws, "restart", {"nonce": 44})
            check(f"restart refused in {state.get('runMode')} with the motor at "
                  f"{state.get('motor')}", reply.get("code") == "session_active", reply)
            return check.ok
        if not do_restart:
            print("  restart: not sent (pass --restart to restart the device)")
            return check.ok

        reply = await ask(ws, "restart", {"nonce": 45})
        check("restart replies first",
              reply.get("restarting") is True and isinstance(reply.get("recording"), bool) and
              reply.get("nonce") == 45, reply)
        again = await ask(ws, "restart", {"nonce": 46})
        check("a second restart gets the same reply", again.get("restarting") is True, again)
        try:
            await asyncio.wait_for(ws.wait_closed(), 10)
            check("the connection drops", True)
            # Since the device closes the sessions itself (2.1.1-dev.15), with 1012 "service
            # restart". Reported, not failed: an older build drops the TCP connection instead.
            code = getattr(ws, "close_code", None)
            print(f"  close code: {code} ({'clean close' if code == 1012 else 'no 1012: an older build, or the close frame was lost'})")
        except asyncio.TimeoutError:
            check("the connection drops within 10 s", False)

    start = time.monotonic()
    while time.monotonic() - start < 60:
        await asyncio.sleep(2)
        try:
            async with websockets.connect(url, open_timeout=3, max_size=2**20) as ws:
                fw = (await ask(ws, "info")).get("fwVersion")
            check("the device is back", True, f"{fw} after {time.monotonic() - start:.0f} s")
            return check.ok
        except (OSError, asyncio.TimeoutError, websockets.exceptions.WebSocketException):
            pass
    check("the device is back within 60 s", False)
    return check.ok


RESET_REASONS = {"unknown", "poweron", "ext", "sw", "panic", "int_wdt", "task_wdt", "wdt",
                 "deepsleep", "brownout", "sdio"}


def check_diag_state(check, st, label=""):
    """The getState diagnostics fields of one reply."""
    num = (int, float)
    free, low, big = st.get("freeHeap"), st.get("minFreeHeap"), st.get("largestFreeBlock")
    # freeHeap and largestFreeBlock are read at different moments, so only the minimum is
    # compared: it never rises, so it is never above a free figure read before it.
    check(f"{label}minFreeHeap <= freeHeap, largestFreeBlock under 320 KB",
          all(isinstance(v, num) for v in (free, low, big)) and 0 < low <= free and
          0 < big < 327680, {"freeHeap": free, "minFreeHeap": low, "largestFreeBlock": big})
    rssi = st.get("wifiRssi", "missing")
    check(f"{label}wifiRssi is null or dBm", rssi is None or
          (isinstance(rssi, int) and -127 <= rssi < 0), rssi)
    check(f"{label}resetReason is a known name", st.get("resetReason") in RESET_REASONS,
          st.get("resetReason"))
    name, elapsed = st.get("recordingName", "missing"), st.get("recordingElapsedMs", "missing")
    check(f"{label}recordingName and recordingElapsedMs follow recording",
          (name is None or (isinstance(name, str) and name.startswith("log-") and
                            name.endswith(".csv"))) and
          (elapsed is None or (isinstance(elapsed, int) and elapsed >= 0)) and
          (elapsed is not None) == (st.get("recording") is True) and
          (not st.get("recording") or name is not None),
          {"recording": st.get("recording"), "recordingName": name, "recordingElapsedMs": elapsed})
    tv, ts = st.get("timeValid"), st.get("timeSynced")
    check(f"{label}timeValid and timeSynced are booleans, synced only if valid",
          isinstance(tv, bool) and isinstance(ts, bool) and (tv or not ts), [tv, ts])
    stacks = st.get("stacks")
    check(f"{label}stacks: main, plugin, httpd in bytes (or null)",
          isinstance(stacks, dict) and {"main", "plugin", "httpd"} <= set(stacks) and
          all(v is None or (isinstance(v, int) and 0 < v < 65536) for v in stacks.values()) and
          stacks.get("httpd") is not None, stacks)
    gap, at, now = st.get("controlGapMaxMs"), st.get("controlGapMaxAt"), st.get("millis")
    check(f"{label}controlGapMaxMs and controlGapMaxAt", isinstance(gap, int) and
          isinstance(at, int) and gap >= 0 and 0 <= at <= now and (gap == 0) == (at == 0),
          {"controlGapMaxMs": gap, "controlGapMaxAt": at, "millis": now})


async def diag(url, reset_gap):
    check = Checks()
    connect = dict(open_timeout=5, max_size=2**20)
    async with websockets.connect(url, **connect) as ws:
        st = await ask(ws, "getState")
        check_diag_state(check, st)
        print(f"  getState reply: {len(json.dumps({'getState': st}, separators=(',', ':')))} bytes")
        print(f"  longest control gap: {st.get('controlGapMaxMs')} ms at {st.get('controlGapMaxAt')}")
        if reset_gap:
            before = await ask(ws, "getState", {"resetControlGap": True})
            await asyncio.sleep(1)
            after = await ask(ws, "getState")
            after_at = after.get("controlGapMaxAt", -1)
            # The reply's millis is read just after the reset: allow a step in between.
            fresh = after_at == 0 or after_at >= before.get("millis", 0) - 100
            check("resetControlGap: the reply has the old value, the next one starts afresh",
                  before.get("controlGapMaxMs", 0) >= st.get("controlGapMaxMs", 0) and fresh,
                  {"before": before.get("controlGapMaxMs"), "after": after.get("controlGapMaxMs"),
                   "afterAt": after.get("controlGapMaxAt"), "resetAt": before.get("millis")})

    # Several clients asking at once.
    async with websockets.connect(url, **connect) as a, websockets.connect(url, **connect) as b, \
            websockets.connect(url, **connect) as c:
        async def three(w):
            return [await ask(w, "getState") for _ in range(3)]
        replies = await asyncio.gather(three(a), three(b), three(c))
        for i, st in enumerate(r for per in replies for r in per):
            check_diag_state(check, st, f"[{i}] ")
    return check.ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("--port", type=int, default=80)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--record", metavar="FILE")
    g.add_argument("--check", metavar="FILE")
    g.add_argument("--rates", action="store_true")
    g.add_argument("--marks", action="store_true")
    g.add_argument("--limits", action="store_true")
    g.add_argument("--schema", action="store_true")
    g.add_argument("--readings", action="store_true")
    g.add_argument("--plugin-install", action="store_true")
    g.add_argument("--logs", action="store_true")
    g.add_argument("--serial", action="store_true")
    g.add_argument("--recording", action="store_true")
    g.add_argument("--clients", action="store_true")
    g.add_argument("--system", action="store_true")
    g.add_argument("--diag", action="store_true")
    ap.add_argument("--restart", action="store_true", help="with --system: restart the device")
    ap.add_argument("--reset-gap", action="store_true",
                    help="with --diag: also check getState resetControlGap (clears the figure)")
    a = ap.parse_args()
    url = f"ws://{a.host}:{a.port}/"

    if a.rates:
        sys.exit(0 if asyncio.run(rates(url)) else 1)
    if a.marks:
        sys.exit(0 if asyncio.run(marks(url)) else 1)
    if a.limits:
        sys.exit(0 if asyncio.run(limits(url)) else 1)
    if a.schema:
        sys.exit(0 if asyncio.run(schema(url)) else 1)
    if a.readings:
        sys.exit(0 if asyncio.run(readings(url)) else 1)
    if a.plugin_install:
        sys.exit(0 if asyncio.run(plugin_install(url)) else 1)
    if a.logs:
        sys.exit(0 if asyncio.run(logs(url)) else 1)
    if a.serial:
        sys.exit(0 if asyncio.run(serial(url)) else 1)
    if a.recording:
        sys.exit(0 if asyncio.run(recording(url)) else 1)
    if a.clients:
        sys.exit(0 if asyncio.run(clients(url)) else 1)
    if a.diag:
        sys.exit(0 if asyncio.run(diag(url, a.reset_gap)) else 1)
    if a.system:
        sys.exit(0 if asyncio.run(system_cmds(url, a.restart)) else 1)

    snap = asyncio.run(snapshot(url))
    if a.record:
        with open(a.record, "w") as f:
            json.dump({k: v for k, v in snap.items() if not k.startswith("_")}, f, indent=1,
                      sort_keys=True)
            f.write("\n")
        print(f"recorded {a.record} (readings {snap['_readingsHz']} Hz, "
              f"{snap['_readingsAfterStop']} after stop)")
        return

    with open(a.check) as f:
        golden = json.load(f)
    problems, additions = [], []
    for name, g in golden.items():
        if name not in snap:
            problems.append(f"{name}: no reply")
        else:
            compare(g, snap[name], name, problems, additions)
    if not 12 <= snap["_readingsHz"] <= 17:
        problems.append(f"default readings rate {snap['_readingsHz']} Hz (expect ~15)")
    if snap["_readingsAfterStop"]:
        problems.append(f"{snap['_readingsAfterStop']} readings after streamReadings: false")
    for a_ in additions:
        print(f"  added: {a_}")
    for p in problems:
        print(f"  FAIL: {p}")
    print(f"default readings {snap['_readingsHz']} Hz; "
          f"{'PASS' if not problems else f'{len(problems)} problem(s)'}")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
