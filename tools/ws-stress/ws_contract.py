#!/usr/bin/env python3
"""
WebSocket API contract test: makes sure a firmware build still answers every existing command in
a shape older clients understand.

The golden file stores only the *shape* of each reply (keys and JSON types, never values), so it
holds no device data. Additions are allowed; a key that disappears or changes type is a failure.

Only side-effect-free commands are sent: nothing here moves the motor, changes settings or mode,
restarts the device or touches files.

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
"""

import argparse
import asyncio
import json
import sys
import time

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
    elif golden != actual:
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
    a = ap.parse_args()
    url = f"ws://{a.host}:{a.port}/"

    if a.rates:
        sys.exit(0 if asyncio.run(rates(url)) else 1)
    if a.marks:
        sys.exit(0 if asyncio.run(marks(url)) else 1)
    if a.limits:
        sys.exit(0 if asyncio.run(limits(url)) else 1)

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
