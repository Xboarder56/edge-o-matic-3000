#!/usr/bin/env python3
"""
Install a plugin on a device over its WebSocket (firmware 2.1.1 with the "pluginInstall" feature).

    python3 plugin_install.py <device-ip> path/to/plugin.json [--restart]

The file is sent in pieces, checked on the device (size, checksum, well-formed JSON, the name) and
only then put in place of the plugin of the same name, if there is one. The device loads plugins
when it starts: pass --restart to restart it once the file is in place.

The device refuses while automatic or plugin mode is running or the motor is on. Requires
`pip install websockets`.
"""

import argparse
import asyncio
import base64
import json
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


async def install(url, data, name, restart):
    async with websockets.connect(url, open_timeout=10, max_size=2**20) as ws:
        info = await ask(ws, "info", {})
        if "pluginInstall" not in info.get("features", []):
            print(f"firmware {info.get('fwVersion')} has no pluginInstall")
            return False

        reply = await ask(ws, "pluginInstall",
                          {"name": name, "size": len(data), "crc32": zlib.crc32(data)})
        if failed(reply):
            print(f"refused: {reply.get('error')} ({reply.get('code')})")
            return False
        step, offset = reply["chunk"], reply["next"]
        print(f"sending {name}: {len(data)} bytes in pieces of {step}"
              + (", replacing the installed one" if reply.get("replaces") else ""))

        while offset < len(data):
            piece = data[offset:offset + step]
            reply = await ask(ws, "pluginInstall", {
                "name": name, "offset": offset, "data": base64.b64encode(piece).decode()})
            if failed(reply):
                print(f"failed at byte {offset}: {reply.get('error')} ({reply.get('code')})")
                return False
            offset = reply["next"]

        if not reply.get("installed"):
            print(f"not installed: {reply}")
            return False
        print(f"installed {name} {reply.get('version')} as {reply.get('path')}")

        if restart and "restartReply" in info.get("features", []):
            # 2.1.1-dev.15 and later reply first, and refuse while a session runs.
            reply = await ask(ws, "restart", {})
            if failed(reply):
                print(f"restart refused: {reply.get('error')} ({reply.get('code')})")
                return False
            print("restarting")
        elif restart:
            await ws.send(json.dumps({"restart": {}}))
            print("restart requested")
        else:
            print("restart the device to load it")
        return True


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("file", help="the plugin's JSON file (mt-sdk build writes dist/plugin.json)")
    ap.add_argument("--port", type=int, default=80)
    ap.add_argument("--restart", action="store_true", help="restart the device afterwards")
    a = ap.parse_args()

    with open(a.file, "rb") as f:
        data = f.read()
    try:
        name = json.loads(data).get("name")
    except (ValueError, AttributeError) as e:
        sys.exit(f"{a.file} is not a plugin (a JSON object): {e}")
    if not isinstance(name, str):
        sys.exit(f"{a.file} has no \"name\"")

    sys.exit(0 if asyncio.run(install(f"ws://{a.host}:{a.port}/", data, name, a.restart)) else 1)


if __name__ == "__main__":
    main()
