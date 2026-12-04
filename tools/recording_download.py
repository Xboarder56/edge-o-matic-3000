#!/usr/bin/env python3
"""
List and download SD-card recordings over a device's WebSocket (firmware 2.1.1 with the "logGet"
feature).

    python3 recording_download.py <device-ip>                       # list the recordings
    python3 recording_download.py <device-ip> log-20261204-101500.csv [more names...]
    python3 recording_download.py <device-ip> --latest              # the last one in name order
    python3 recording_download.py <device-ip> --all -o recordings/

Files are written to the folder given with -o (default: the current one). A file that is already
there with the same size is skipped, and nothing is ever overwritten with a shorter copy: the
download goes to "<name>.part" and takes the name only when it is complete.

The device refuses downloads while automatic or plugin mode is running, the motor is on, or a
recording is being written; the list works at any time. Requires `pip install websockets`.
"""

import argparse
import asyncio
import base64
import json
import os
import sys
import zlib

import websockets


async def ask(ws, command, args, timeout=15.0):
    """Send one command and return its reply object, skipping broadcasts."""
    await ws.send(json.dumps({command: args}))
    while True:
        msg = json.loads(await asyncio.wait_for(ws.recv(), timeout))
        if isinstance(msg, dict) and command in msg:
            return msg[command]


def failed(reply):
    return isinstance(reply, dict) and ("error" in reply or "code" in reply)


async def list_logs(ws):
    logs, offset = [], 0
    while offset is not None:
        reply = await ask(ws, "logList", {"offset": offset})
        if failed(reply):
            sys.exit(f"logList: {reply.get('error')} ({reply.get('code')})")
        logs += reply["logs"]
        offset = reply.get("next")
    return logs


async def download(ws, log, folder):
    name, size = log["name"], log["size"]
    path = os.path.join(folder, name)
    if os.path.exists(path) and os.path.getsize(path) == size:
        print(f"{name}: already here ({size} bytes)")
        return True
    if log.get("recording"):
        print(f"{name}: being recorded, skipped")
        return False

    offset, crc, problem = 0, 0, None
    with open(path + ".part", "wb") as f:
        while problem is None:
            reply = await ask(ws, "logGet", {"name": name, "offset": offset})
            if failed(reply):
                problem = f"{reply.get('error')} ({reply.get('code')})"
                break
            piece = base64.b64decode(reply["data"], validate=True)
            if len(piece) != reply["length"] or zlib.crc32(piece) != reply["crc32"]:
                problem = "damaged piece"
                break
            f.write(piece)
            crc = zlib.crc32(piece, crc)
            offset = reply["next"]
            if reply["eof"]:
                break
            if sys.stdout.isatty():
                print(f"\r{name}: {offset} of {reply['size']} bytes", end="", flush=True)
    if problem is not None:
        os.remove(path + ".part")
        print(f"{name}: {problem} at byte {offset}")
        return False
    os.replace(path + ".part", path)
    print(f"{chr(13) if sys.stdout.isatty() else ''}{name}: {offset} bytes, crc32 {crc:08x}")
    return True


async def run(url, a):
    async with websockets.connect(url, open_timeout=10, max_size=2**20) as ws:
        info = await ask(ws, "info", {})
        if "logGet" not in info.get("features", []):
            print(f"firmware {info.get('fwVersion')} has no logGet")
            return False
        logs = sorted(await list_logs(ws), key=lambda log: log["name"])

        if a.all:
            wanted = logs
        elif a.latest:
            done = [log for log in logs if not log.get("recording")]
            wanted = done[-1:]
        elif a.names:
            by_name = {log["name"]: log for log in logs}
            missing = [n for n in a.names if n not in by_name]
            if missing:
                print("not on the card: " + ", ".join(missing))
                return False
            wanted = [by_name[n] for n in a.names]
        else:
            for log in logs:
                print(f"{log['size']:>10}  {log['name']}"
                      + ("  (being recorded)" if log.get("recording") else ""))
            print(f"{len(logs)} recording(s)")
            return True

        os.makedirs(a.out, exist_ok=True)
        ok = True
        for log in wanted:
            ok &= await download(ws, log, a.out)
        return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("names", nargs="*", help="recordings to download; none lists them")
    ap.add_argument("--port", type=int, default=80)
    ap.add_argument("--latest", action="store_true", help="download the last one in name order")
    ap.add_argument("--all", action="store_true", help="download every recording not yet here")
    ap.add_argument("-o", "--out", default=".", help="folder to write to")
    a = ap.parse_intermixed_args()
    sys.exit(0 if asyncio.run(run(f"ws://{a.host}:{a.port}/", a)) else 1)


if __name__ == "__main__":
    main()
