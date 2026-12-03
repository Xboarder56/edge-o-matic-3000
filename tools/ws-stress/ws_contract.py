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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("--port", type=int, default=80)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--record", metavar="FILE")
    g.add_argument("--check", metavar="FILE")
    g.add_argument("--rates", action="store_true")
    a = ap.parse_args()
    url = f"ws://{a.host}:{a.port}/"

    if a.rates:
        sys.exit(0 if asyncio.run(rates(url)) else 1)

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
