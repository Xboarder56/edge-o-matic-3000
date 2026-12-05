#!/usr/bin/env python3
"""A pretend Edge-o-Matic 3000 for developing and testing the web UI (doc/WebUI.md, "Developing").

Like the device, one address serves both: a plain GET / gets the page (rebuilt from web/ui/src on
every request, gzipped, with an ETag) and an upgrade on / gets the v1 WebSocket. There is no /ui.
The page is the development build (build_page.py --dev: ?ws=host:port, from localhost only, points
it at another device or mock); --prod serves the firmware's build instead. A simulated session
makes readings and events. It answers the commands the page uses, with the device's refusals, from the settings
schema dumped from the firmware (fixtures/device.json).

    python3 web/ui/dev/mock_device.py [--port 8080] [--host 127.0.0.1] [--prod] [--no-minify]

Needs the Python package websockets 13 or later (pip install websockets). Test hooks, plain GET,
each answering JSON:

    /_mock/state                     the simulated device
    /_mock/set?mode=auto&sd=0&...    mode, motor, sd, lock, slowcard, race, retake, corrupt, slowlog
                                     (ms per download or upload piece),
                                     time_valid, synced, fail_next (a code),
                                     nostop=1 (firmware before the "stop" command),
                                     button=1 (a press of a device button: ends a stop's hold)
                                     knob=1 (a turn of the knob: ends the hold, and in manual
                                     mode moves the motor by delta, default 10)
                                     busy=ms (the device is busy for ms: every command waits,
                                     as behind a slow recordingStart)
    /_mock/drop                      close every WebSocket at once (as a Wi-Fi drop)
    /_mock/down?s=5                  drop them and refuse new ones for s seconds
    /_mock/log                       commands received, by name, and the last frames (_t: when
                                     each ran, in ms of the clock /_mock/state reports as now)
"""
import argparse
import asyncio
import base64
import gzip
import json
import math
import os
import random
import re
import sys
import time
import zlib
from urllib.parse import parse_qs, urlsplit

from websockets.asyncio.server import serve
from websockets.datastructures import Headers
from websockets.http11 import Response

HERE = os.path.dirname(os.path.abspath(__file__))
UI = os.path.dirname(HERE)
sys.path.insert(0, UI)
import build_page  # noqa: E402

FIXTURE = os.path.join(HERE, "fixtures", "device.json")
# A password no test may ever find in the page: configList sends it in plain text, as the device does.
WIFI_SECRET = "MOCK-wifi-secret-7f3a"
FEATURES = [
    "readingsHz", "errorCodes", "getWiFiStatus", "getSDStatus", "getState", "streamEvents",
    "recordingState", "mark", "calibration", "configSchema", "readingsFull", "denialReason",
    "pluginInstall", "logGet", "serialCmd", "readingsDropped", "recordingControl", "clientList",
    "pluginRemove", "setTime", "configSave", "timeQuery", "restartReply", "configRestart", "stop",
]
CSV_HEADER = ("millis,pressure,avg_pressure,arousal,motor_speed,sensitivity_threshold,detect_state,"
              "detect_mode_used,baseline,sustained_ms,peak_count,last_interval_ms,events\n")
MODES = ["MANUAL_CONTROL", "AUTOMAITC_CONTROL", "PLUGIN_CONTROL"]
DETECT = ["IDLE", "SUSTAINED", "RHYTHMIC", "DETECTED"]
MAX_SOCKETS = 4
PLUGIN_MAX = 49152


class Refused(Exception):
    def __init__(self, code, error=None, **extra):
        super().__init__(code)
        self.reply = {"code": code}
        if error:
            self.reply["error"] = error
        self.reply.update(extra)


def synthetic_csv(rows, seed):
    """A recording as the device writes it: squeezes, denials, a few marks."""
    rnd = random.Random(seed)
    out = [CSV_HEADER]
    arousal = 0.0
    motor = 20
    limit = 600
    last_p = 1000.0
    sq = None
    t = 0
    for i in range(rows):
        t += 29
        if sq is None and rnd.random() < 0.02:
            sq = (t, rnd.randint(500, 1200), rnd.randint(80, 400))
        p = 1000.0 + rnd.gauss(0, 3)
        if sq:
            k = (t - sq[0]) / sq[1]
            if k >= 1:
                sq = None
            else:
                p += sq[2] * math.sin(math.pi * k)
        arousal = max(0.0, arousal * 0.995 + max(0.0, p - last_p) * 0.8)
        last_p = p
        ev = []
        if arousal >= limit:
            ev.append("denial")
            motor = 0
            arousal *= 0.9
        elif motor < 180:
            motor += 1
        if i % 2000 == 1000:
            ev.append("mark%d" % (1 + (i // 2000) % 9))
        out.append("%d,%d,%d,%d,%d,%d,%d,%s,%d,%d,%d,%d,%s\n" % (
            t, p, p, arousal, motor, limit, 0, "S", 1000, 0, 0, 0, "|".join(ev)))
    return "".join(out).encode()


class Client:
    def __init__(self, ws, cid):
        self.ws = ws
        self.id = cid
        self.readings_ms = 0
        self.next_due = 0
        self.system = False
        self.events = False
        self.connected = time.monotonic()
        self.last_cmd = None
        self.dropped = 0
        self.queue = asyncio.Queue()
        self.pending_readings = 0


class Device:
    def __init__(self):
        with open(FIXTURE, encoding="utf-8") as f:
            fx = json.load(f)
        self.schema_help = [it for p in fx["schemaPagesHelp"] for it in p["items"]]
        self.schema_nohelp = [it for p in fx["schemaPagesNoHelp"] for it in p["items"]]
        self.by_key = {it["key"]: it for it in self.schema_help}
        self.config = dict(fx["configList"])
        self.config.update({"wifi_on": True, "wifi_ssid": "MockNet", "wifi_key": WIFI_SECRET})
        self.logs = {
            "log-boot3-120.csv": synthetic_csv(40, 1),
            "log-20261203-220000.csv": synthetic_csv(500, 2),
            "log-20261204-093000.csv": synthetic_csv(7000, 3),
        }
        self.plugins = [
            {"name": "smart-lock", "displayName": "Smart Lock", "type": "feature",
             "description": "Locks the device buttons during a session"},
        ]
        self.skipped = [{"path": "/plugins/broken/plugin.json", "reason": "crash", "turnedOff": True}]
        self.plugin_files = {}  # installed, loaded at the next restart
        self.removed = set()
        self.clients = []
        self.next_id = 1
        self.lock = asyncio.Lock()  # the device runs one command at a time, for every client
        self.down_until = 0
        self.log_counts = {}
        self.log_frames = []
        self.hooks = {"sd": True, "slowcard": False, "race": False, "retake": False, "corrupt": 0,
                      "fail_next": None, "synced": False, "slowlog": 0, "nostop": False}
        self.busy_until = 0.0
        self.time_offset = None  # wall clock - monotonic, once set
        self.boot()

    # ---- state ----
    def boot(self):
        self.t0 = time.monotonic()
        self.boots = getattr(self, "boots", 0) + 1
        self.mode = 0
        self.motor = 0
        self.motor_f = 0.0
        self.stop_latched = False  # RAM only, as on the device: a restart clears it
        self.arousal = 0.0
        self.pressure = 1000.0
        self.pavg = 1000.0
        self.baseline = 1000
        self.last_p = 1000.0
        self.trough = 1000
        self.denials = 0
        self.seq = 0
        self.ctl = "running"
        self.cooldown_until = 0
        self.holdoff_until = 0
        self.ctl_left = 0
        self.detect = 0
        self.sustained_ms = 0
        self.squeeze = None
        self.next_squeeze = 2000
        self.recording = None
        self.saving_until = 0
        self.saving_name = None
        self.lock_state = {"locked": False, "reason": ""}
        self.gap_max = 31
        self.gap_at = 0
        self.upload = None
        self.restarting = False
        self.skipped_rows = 0
        # A restart loads what was installed and drops what was removed.
        for name, data in self.plugin_files.items():
            doc = json.loads(data)
            self.plugins = [p for p in self.plugins if p["name"] != name]
            self.plugins.append({"name": name, "displayName": doc.get("displayName", name), "type": "feature",
                                 "description": doc.get("description", "")})
        self.plugin_files = {}
        self.plugins = [p for p in self.plugins if p["name"].lower() not in self.removed]
        self.removed = set()

    def millis(self):
        return int((time.monotonic() - self.t0) * 1000)

    def wall(self):
        return None if self.time_offset is None else time.time() if self.hooks["synced"] else time.monotonic() + self.time_offset

    def session_active(self):
        return self.mode != 0 or self.motor > 0

    def threshold(self):
        return self.config["sensitivity_threshold"]

    # ---- simulation, 35 steps a second ----
    def step(self):
        self.seq += 1
        now = self.millis()
        cfg = self.config
        intensity = self.motor / 255
        if self.squeeze is None and now >= self.next_squeeze:
            self.squeeze = (now, random.randint(500, 1300), random.randint(60, 350) * (0.6 + intensity))
            self.next_squeeze = now + random.randint(1500, 5000) / (0.6 + intensity)
        p = self.baseline + random.gauss(0, 3)
        if self.squeeze:
            k = (now - self.squeeze[0]) / self.squeeze[1]
            if k >= 1:
                self.squeeze = None
            else:
                p += self.squeeze[2] * math.sin(math.pi * k)
        self.pressure = p
        self.pavg = self.pavg * 0.8 + p * 0.2
        rise = p - self.last_p
        self.last_p = p
        self.trough = min(self.trough + 0.2, p)
        self.arousal = max(0.0, self.arousal * (0.9925 if self.mode != 0 or self.motor else 0.99) + max(0.0, rise) * (0.7 + intensity))
        if cfg.get("od_clench_arousal_boost") and self.detect == 1:
            self.arousal += cfg.get("od_clench_arousal_boost_amount", 5)
        # detection: a clench is pressure od_sustained_threshold above rest
        above = p - self.baseline > cfg.get("od_sustained_threshold", 200) * 0.5
        if above and self.arousal >= self.threshold() * cfg.get("od_arousal_gate_percent", 70) / 100:
            if self.detect == 0:
                self.detect = 1
                self.emit_event("edge_start", int(self.arousal))
            self.sustained_ms += 29
            if self.sustained_ms > cfg.get("od_sustained_fallback_ms", 5000) and self.detect != 3:
                self.detect = 3
                self.emit_event("orgasm_start", int(self.arousal))
        elif self.detect in (1, 2) or (self.detect == 3 and not above):
            self.detect = 0
            self.sustained_ms = 0
        # automatic mode
        if self.mode == 1:
            if self.ctl == "cooldown":
                self.motor = 0
                self.motor_f = 0
                self.ctl_left = max(0, self.cooldown_until - now)
                if now >= self.cooldown_until:
                    self.ctl = "resuming"
                    self.holdoff_until = now + cfg.get("arousal_holdoff_ms", 1000)
                    self.motor_f = cfg["motor_min_speed"]
            else:
                ramp = max(1, cfg.get("motor_ramp_time_s", 30)) * 35
                self.motor_f = min(cfg["motor_max_speed"], max(self.motor_f, cfg["motor_min_speed"]) + (cfg["motor_max_speed"] - cfg["motor_min_speed"]) / ramp)
                self.motor = int(self.motor_f)
                if self.ctl == "resuming" and now >= self.holdoff_until:
                    self.ctl = "running"
                if self.ctl == "running" and self.arousal >= self.threshold():
                    self.denials += 1
                    self.ctl = "cooldown"
                    self.cooldown_until = now + cfg.get("cooldown_delay_ms", 1000) + random.randint(0, cfg.get("cooldown_random_ms", 1000))
                    self.motor = 0
                    self.motor_f = 0
                    self.emit_event("orgasm_denial", int(self.arousal), reason="limit")
                    self.mark_row("denial")
        elif self.mode == 2:
            self.motor = 100
        if self.recording:
            r = self.recording
            ev = "|".join(r["pending"])
            r["pending"] = []
            r["rows"].append("%d,%d,%d,%d,%d,%d,%d,%s,%d,%d,%d,%d,%s\n" % (
                now - r["t0"], self.pressure, self.pavg, self.arousal, self.motor, self.threshold(), self.detect, "S",
                self.baseline, self.sustained_ms, 0, 0, ev))
        return now

    def reading(self, now):
        return {"readings": {
            "pressure": int(self.pressure), "pavg": int(self.pavg), "motor": self.motor, "arousal": int(self.arousal),
            "denials": self.denials, "millis": now + 1, "runMode": MODES[self.mode], "detectState": DETECT[self.detect],
            "detectBaseline": self.baseline, "detectPeakCount": 0, "detectSustainedMs": self.sustained_ms,
            "detectLastIntervalMs": 0, "threshold": self.threshold(), "detectMode": "S", "seq": self.seq,
            "sampleMs": now, "ctl": self.ctl, "ctlLeftMs": self.ctl_left if self.mode == 1 and self.ctl == "cooldown" else 0,
            "trough": int(self.trough), **({} if self.hooks["nostop"] else {"stopLatched": self.stop_latched})}}

    def mark_row(self, name):
        if self.recording:
            self.recording["pending"].append(name)

    def emit_event(self, name, value, **extra):
        ev = {"name": name, "value": value, "millis": self.millis()}
        ev.update(extra)
        for c in self.clients:
            if c.events:
                c.queue.put_nowait({"event": ev})

    def broadcast_system(self, msg):
        for c in self.clients:
            if c.system:
                c.queue.put_nowait(msg)

    # ---- commands ----
    async def handle(self, client, text):
        if len(text) > 4096:
            client.queue.put_nowait({"error": "Frame too large", "code": "frame_too_large"})
            client.queue.put_nowait(None)
            return
        try:
            msg = json.loads(text)
        except ValueError:
            client.queue.put_nowait({"error": "Parse error", "code": "parse_error"})
            return
        if not isinstance(msg, dict):
            client.queue.put_nowait({"error": "Parse error", "code": "parse_error"})
            return
        client.last_cmd = time.monotonic()
        wait = self.busy_until - time.monotonic()
        if wait > 0:
            await asyncio.sleep(wait)
        out = {}
        async with self.lock:
            self.log_frames.append(dict(msg, _t=int(time.monotonic() * 1000)))
            del self.log_frames[:-80]
            for cmd, arg in msg.items():
                self.log_counts[cmd] = self.log_counts.get(cmd, 0) + 1
                nonce = arg.get("nonce") if isinstance(arg, dict) else None
                fn = getattr(self, "cmd_" + cmd, None)
                try:
                    if self.hooks["fail_next"] and cmd not in ("getState", "streamReadings", "streamEvents", "info"):
                        code = self.hooks["fail_next"]
                        self.hooks["fail_next"] = None
                        raise Refused(code)
                    if fn is None:
                        raise Refused("unknown_command", "NOT IMPLEMENTED")
                    reply = await fn(arg, client) if asyncio.iscoroutinefunction(fn) else fn(arg, client)
                except Refused as e:
                    reply = dict(e.reply)
                if reply is None:
                    reply = {}
                if nonce is not None:
                    reply["nonce"] = nonce
                if reply:
                    out[cmd] = reply
        if out:
            client.queue.put_nowait(out)

    def cmd_info(self, arg, c):
        return {"device": "Edge-o-Matic 3000", "serial": "MOCK0001", "hwVersion": "2.4.1",
                "fwVersion": "2.1.1-dev.15+mock", "apiLevel": 1,
                "features": [f for f in FEATURES if not (f == "stop" and self.hooks["nostop"])], "readingsMaxHz": 50,
                "maxFrame": 4096, "maxDepth": 8}

    def cmd_getState(self, arg, c):
        s = {
            "runMode": MODES[self.mode], "mode": self.mode, "motor": self.motor, "motorMax": self.config["motor_max_speed"],
            "arousal": int(self.arousal), "threshold": self.threshold(), "pressure": int(self.pressure),
            "denials": self.denials, "pluginControl": self.mode == 2, "recording": self.recording is not None,
            "recordingDropped": 0, "recordingWriterStackMin": 3480 if self.boots > 1 or self.logs else 0,
            "sdCard": self.hooks["sd"],
            "recordingName": self.recording["name"] if self.recording else (self.saving_name if time.monotonic() < self.saving_until else None),
            "recordingElapsedMs": self.millis() - self.recording["t0"] if self.recording else None,
            "timeValid": self.time_offset is not None, "timeSynced": self.hooks["synced"],
            "lock": dict(self.lock_state),
            "detection": {"armed": bool(self.config.get("od_detection_armed", True)), "state": DETECT[self.detect]},
            "wifiOn": True, "btOn": False, "freeHeap": 61234, "minFreeHeap": 38211, "largestFreeBlock": 30708,
            "wifiRssi": -58, "resetReason": "sw" if self.boots > 1 else "poweron", "controlGapMaxMs": self.gap_max,
            "controlGapMaxAt": self.gap_at, "stacks": {"main": 1840, "plugin": None, "httpd": 1210},
            "readingsDropped": c.dropped, "readingsSkipped": self.skipped_rows,
            "clients": len(self.clients), "readingsSubscribers": sum(1 for x in self.clients if x.readings_ms),
            "fwVersion": "2.1.1-dev.15+mock", "millis": self.millis(),
        }
        if not self.hooks["nostop"]:
            s["stopLatched"] = self.stop_latched
        if isinstance(arg, dict) and arg.get("resetControlGap") is True:
            self.gap_max = 0
            self.gap_at = 0
        return s

    def cmd_configList(self, arg, c):
        out = dict(self.config)
        out["_filename"] = "/config.json"
        out["$version"] = 1
        return out

    def schema_items(self, help_):
        items = [dict(it) for it in (self.schema_help if help_ else self.schema_nohelp)]
        for it in items:
            if it["key"] == "motor_min_speed":
                it["max"] = self.config["motor_max_speed"]
            if it["key"] == "od_rhythmic_interval_max_ms":
                it["min"] = self.config["od_rhythmic_interval_min_ms"]
        return items

    def cmd_configSchema(self, arg, c):
        arg = arg if isinstance(arg, dict) else {}
        help_ = arg.get("help", True)
        if not isinstance(help_, bool):
            raise Refused("invalid_argument", errno=1)
        items = self.schema_items(help_)
        if "key" in arg:
            hit = [it for it in items if it["key"].lower() == str(arg["key"]).lower()]
            if not hit:
                raise Refused("not_found", errno=255)
            return {"total": len(items), "offset": items.index(hit[0]), "count": 1, "items": hit}
        offset = arg.get("offset", 0)
        if not isinstance(offset, int) or offset < 0 or offset > len(items):
            raise Refused("invalid_argument", errno=1)
        page, size = [], 0
        for it in items[offset:]:
            n = len(json.dumps(it))
            if page and size + n > 2900:
                break
            page.append(it)
            size += n
        out = {"total": len(items), "offset": offset, "count": len(page), "items": page}
        if offset + len(page) < len(items):
            out["next"] = offset + len(page)
        return out

    def coerce(self, key, v):
        it = self.by_key.get(key)
        if it is None:
            return None
        t = it["type"]
        if t == "bool":
            if not isinstance(v, bool):
                raise Refused("invalid_argument", errno=1)
            return v
        if t in ("int", "enum"):
            if not isinstance(v, (int, float)) or isinstance(v, bool):
                raise Refused("invalid_argument", errno=1)
            v = int(v)
            lo = it.get("min")
            hi = it.get("max")
            if key == "motor_min_speed":
                hi = self.config["motor_max_speed"]
            if lo is not None and v < lo:
                v = lo
            if hi is not None and v > hi:
                v = hi
            if it.get("minNonZero") and 0 < v < it["minNonZero"]:
                v = it["minNonZero"]
            return v
        if not isinstance(v, str):
            raise Refused("invalid_argument", errno=1)
        return v[: it.get("maxLen", 255)]

    def cmd_configSet(self, arg, c):
        if not isinstance(arg, dict):
            raise Refused("invalid_argument", errno=1)
        vals = {k: v for k, v in arg.items() if k != "nonce"}
        if "remote_console_enabled" in vals and vals["remote_console_enabled"] != self.config["remote_console_enabled"]:
            raise Refused("local_only", "remote_console_enabled can only be changed on the device")
        if "time_zone" in vals and not re.match(r"^[A-Za-z]{3,}[-+]?\d", str(vals["time_zone"])):
            raise Refused("invalid_argument", "time_zone is not a POSIX TZ string", errno=1)
        new = {}
        for k, v in vals.items():
            cv = self.coerce(k, v)
            if cv is not None or k in self.by_key:
                new[k] = cv
        changed = [k for k, v in new.items() if self.config.get(k) != v]
        restart = [k for k in changed if self.by_key[k].get("restart")]
        self.config.update(new)
        if changed:
            asyncio.get_running_loop().call_later(0.3, self.saved)
        out = {}
        if restart:
            out = {"restartNeeded": True, "restartKeys": restart}
        return out

    def saved(self):
        msg = dict(self.config)
        self.broadcast_system({"configList": msg})
        self.emit_event("config_changed", 0)

    def cmd_configSave(self, arg, c):
        if not self.hooks["sd"]:
            raise Refused("no_sd")
        return {"saved": True, "path": "/config.json"}

    def set_mode(self, m):
        if m != self.mode:
            self.mode = m
            if m == 1:
                self.ctl = "running"
                self.motor_f = self.config["motor_min_speed"]
            self.emit_event("mode_set", m, runMode=MODES[m])
            self.mark_row(["mode_manual", "mode_auto", "mode_plugin"][m])

    def cmd_setMode(self, arg, c):
        names = {"manual": 0, "automatic": 1, "manual_control": 0, "automaitc_control": 1, "plugin_control": 2}
        if not isinstance(arg, str) or arg.lower() not in names:
            raise Refused("invalid_argument", errno=1)
        if names[arg.lower()] != 0:
            self.stop_latched = False  # automatic or plugin control ends a stop's hold
        self.set_mode(names[arg.lower()])
        return {"mode": MODES[self.mode]}

    def cmd_setMotor(self, arg, c):
        if not isinstance(arg, (int, float)) or isinstance(arg, bool):
            raise Refused("invalid_argument", errno=1)
        speed = max(0, min(255, int(arg)))
        if speed > 0:
            self.stop_latched = False  # a speed ends a stop's hold; 0 keeps it
        out = {}
        was = self.mode
        before = self.motor
        if self.mode != 0:
            self.set_mode(0)
            out["mode"] = MODES[0]
        self.motor = speed
        loop = asyncio.get_running_loop()
        if speed == 0 and was == 1 and self.hooks["race"]:
            # An automatic step already under way writes its speed just after the stop; manual mode
            # then keeps it (doc/WebUI.md, "STOP").
            loop.call_later(0.05, lambda: setattr(self, "motor", max(before, 60)))
        if speed == 0 and was == 2 and self.hooks["retake"]:
            loop.call_later(0.3, self.plugin_retake)
        out["speed"] = speed
        return out

    def plugin_retake(self):
        # A plugin asks for the motor again. The device refuses it while a stop holds.
        if self.stop_latched:
            return
        self.set_mode(2)
        self.motor = 100

    def cmd_stop(self, arg, c):
        # As the firmware: manual, motor 0, held. The control loop applies it again, so neither an
        # automatic step under way (race) nor a plugin (retake) can start the motor afterwards.
        if self.hooks["nostop"]:
            raise Refused("unknown_command", "NOT IMPLEMENTED")
        was = self.mode
        self.stop_latched = True
        if self.mode != 0:
            self.set_mode(0)
        self.motor = 0
        self.motor_f = 0.0
        if was == 2 and self.hooks["retake"]:
            asyncio.get_running_loop().call_later(0.3, self.plugin_retake)
        return {"mode": MODES[self.mode], "motor": self.motor, "stopLatched": self.stop_latched,
                "millis": self.millis()}

    def cmd_streamReadings(self, arg, c):
        if arg is False:
            c.readings_ms = 0
            return None
        hz = 15
        out = {}
        if isinstance(arg, dict) and "hz" in arg:
            if not isinstance(arg["hz"], (int, float)):
                raise Refused("invalid_argument", errno=1)
            hz = max(1, min(50, arg["hz"]))
            out["hz"] = hz
        c.readings_ms = int(1000 / hz + 0.5)
        c.system = True
        return out

    def cmd_streamEvents(self, arg, c):
        c.events = arg is not False
        return None

    def cmd_resetDenials(self, arg, c):
        self.denials = 0
        return {"denials": 0}

    def cmd_setLock(self, arg, c):
        if not isinstance(arg, dict) or not isinstance(arg.get("locked"), bool):
            raise Refused("invalid_argument", errno=1)
        self.lock_state = {"locked": arg["locked"], "reason": arg.get("reason", "Remote lock") if arg["locked"] else ""}
        self.emit_event("lock_changed", int(arg["locked"]), **self.lock_state)
        return dict(self.lock_state)

    def cmd_mark(self, arg, c):
        mid = 1
        if isinstance(arg, dict):
            mid = arg.get("id", 1)
        elif isinstance(arg, int) and not isinstance(arg, bool):
            mid = arg
        if not isinstance(mid, int) or not 1 <= mid <= 9:
            raise Refused("invalid_argument", errno=1)
        rec = self.recording is not None
        self.mark_row("mark%d" % mid)
        self.emit_event("mark", mid, recording=rec)
        return {"id": mid, "recording": rec}

    async def cmd_recordingStart(self, arg, c):
        if not self.hooks["sd"]:
            raise Refused("no_sd")
        if time.monotonic() < self.saving_until:
            raise Refused("saving")
        if self.recording:
            return {"recording": True, "name": self.recording["name"]}
        await asyncio.sleep(1.0 if self.hooks["slowcard"] else 0.25)
        w = self.wall()
        name = time.strftime("log-%Y%m%d-%H%M%S.csv", time.localtime(w)) if w else "log-boot%d-%d.csv" % (self.boots, self.millis() // 1000)
        self.recording = {"name": name, "t0": self.millis(), "rows": [CSV_HEADER], "pending": []}
        if self.hooks["slowcard"]:
            return {"recording": True, "starting": True}
        return {"recording": True, "name": name}

    async def cmd_recordingStop(self, arg, c):
        if not self.recording:
            return {"recording": False}
        r = self.recording
        self.recording = None
        self.logs[r["name"]] = "".join(r["rows"]).encode()
        self.saving_name = r["name"]
        if self.hooks["slowcard"]:
            self.saving_until = time.monotonic() + 3
            await asyncio.sleep(1.0)
            return {"recording": False, "name": r["name"], "saving": True}
        await asyncio.sleep(0.2)
        return {"recording": False, "name": r["name"], "dropped": 0, "writerStackFree": 3480}

    def open_name(self):
        if self.recording:
            return self.recording["name"]
        if time.monotonic() < self.saving_until:
            return self.saving_name
        return None

    def cmd_logList(self, arg, c):
        if not self.hooks["sd"]:
            raise Refused("no_sd")
        offset = arg.get("offset", 0) if isinstance(arg, dict) else 0
        if not isinstance(offset, int) or offset < 0:
            raise Refused("invalid_argument", errno=1)
        names = sorted(self.logs)
        if self.recording:
            names.append(self.recording["name"])
        page = names[offset:offset + 60]
        logs = []
        for n in page:
            e = {"name": n, "size": len(self.logs.get(n, b"")) if n in self.logs else sum(len(x) for x in self.recording["rows"])}
            if n == self.open_name():
                e["recording"] = True
            logs.append(e)
        out = {"offset": offset, "count": len(logs), "logs": logs}
        if offset + len(page) < len(names):
            out["next"] = offset + len(page)
        return out

    async def cmd_logGet(self, arg, c):
        if not isinstance(arg, dict):
            raise Refused("invalid_argument", errno=1)
        if not self.hooks["sd"]:
            raise Refused("no_sd")
        if self.session_active():
            raise Refused("session_active")
        if self.open_name():
            raise Refused("recording_active")
        name = arg.get("name")
        if not isinstance(name, str) or not re.match(r"^[A-Za-z0-9._-]+\.csv$", name):
            raise Refused("invalid_argument", errno=1)
        if name not in self.logs:
            raise Refused("not_found", errno=255)
        if self.hooks["slowlog"]:
            await asyncio.sleep(self.hooks["slowlog"] / 1000)
        data = self.logs[name]
        offset = arg.get("offset", 0)
        length = arg.get("length", 2048)
        if not isinstance(offset, int) or offset < 0 or not isinstance(length, int) or not 1 <= length <= 2048:
            raise Refused("invalid_argument", errno=1, chunk=2048)
        if offset > len(data):
            raise Refused("bad_offset", size=len(data))
        piece = data[offset:offset + length]
        crc = zlib.crc32(piece)
        if self.hooks["corrupt"] > 0 and piece:
            self.hooks["corrupt"] -= 1
            piece = bytes([piece[0] ^ 0x55]) + piece[1:]
        nxt = offset + len(piece)
        return {"name": name, "size": len(data), "offset": offset, "length": len(piece), "crc32": crc,
                "next": nxt, "eof": nxt >= len(data), "data": base64.b64encode(piece).decode()}

    def cmd_pluginList(self, arg, c):
        return {"plugins": self.plugins, "skipped": self.skipped}

    def plugin_guard(self):
        if not self.hooks["sd"]:
            raise Refused("no_sd")
        if self.session_active():
            raise Refused("session_active")

    async def cmd_pluginInstall(self, arg, c):
        if not isinstance(arg, dict) or not isinstance(arg.get("name"), str) or not re.match(r"^[A-Za-z0-9_-]{1,32}$", arg["name"]):
            raise Refused("invalid_argument", errno=1)
        name = arg["name"]
        if arg.get("abort") is True:
            had = self.upload is not None and self.upload["name"] == name
            if had:
                self.upload = None
            return {"aborted": had}
        self.plugin_guard()
        if "size" in arg:
            size = arg["size"]
            if not isinstance(size, int) or size <= 0:
                raise Refused("invalid_argument", errno=1)
            if size > PLUGIN_MAX:
                raise Refused("too_large", maxSize=PLUGIN_MAX)
            self.upload = {"name": name, "size": size, "crc": arg.get("crc32"), "data": bytearray()}
            replaces = any(p["name"] == name for p in self.plugins) or name in self.plugin_files
            return {"chunk": 2048, "next": 0, "replaces": replaces}
        up = self.upload
        if not up or up["name"] != name:
            raise Refused("no_upload")
        if self.hooks["slowlog"]:
            await asyncio.sleep(self.hooks["slowlog"] / 1000)
        if arg.get("offset") != len(up["data"]):
            raise Refused("bad_offset", next=len(up["data"]))
        try:
            piece = base64.b64decode(arg.get("data", ""), validate=True)
        except Exception:
            raise Refused("invalid_argument", errno=1)
        if len(piece) > 2048 or len(up["data"]) + len(piece) > up["size"]:
            raise Refused("invalid_argument", errno=1)
        up["data"] += piece
        if len(up["data"]) < up["size"]:
            return {"next": len(up["data"])}
        self.upload = None
        data = bytes(up["data"])
        if up["crc"] is not None and zlib.crc32(data) != up["crc"]:
            raise Refused("crc_mismatch")
        try:
            doc = json.loads(data)
            assert isinstance(doc, dict)
        except Exception:
            raise Refused("invalid_json")
        if doc.get("name") != name:
            raise Refused("name_mismatch", pluginName=doc.get("name"))
        replaced = any(p["name"] == name for p in self.plugins) or name in self.plugin_files
        self.plugin_files[name] = data
        self.removed.discard(name.lower())
        self.emit_event("plugin_installed", len(data), plugin=name, version=str(doc.get("version", "")))
        return {"next": len(data), "version": str(doc.get("version", "")), "path": "/plugins/%s/plugin.json" % name,
                "replaced": replaced, "restartNeeded": True, "installed": True}

    def cmd_pluginRemove(self, arg, c):
        if not isinstance(arg, dict) or not isinstance(arg.get("name"), str) or not re.match(r"^[A-Za-z0-9_-]{1,32}$", arg["name"]):
            raise Refused("invalid_argument", errno=1)
        self.plugin_guard()
        name = arg["name"].lower()
        loaded = [p for p in self.plugins if p["name"].lower() == name]
        if not loaded and name not in {k.lower() for k in self.plugin_files} and name not in self.removed:
            raise Refused("not_found", removed=False)
        self.removed.add(name)
        self.plugin_files = {k: v for k, v in self.plugin_files.items() if k.lower() != name}
        return {"name": arg["name"], "paths": ["/plugins/%s/plugin.off" % name], "removed": True, "restartNeeded": bool(loaded)}

    def cmd_clientList(self, arg, c):
        now = time.monotonic()
        out = []
        for x in self.clients:
            e = {"id": x.id, "ip": "127.0.0.1", "port": 50000 + x.id, "connectedMs": int((now - x.connected) * 1000),
                 "readingsHz": round(1000 / x.readings_ms, 1) if x.readings_ms else 0, "events": x.events,
                 "readingsDropped": x.dropped}
            if x is c:
                e["you"] = True
            if x.last_cmd is not None:
                e["lastCommandAgoMs"] = int((now - x.last_cmd) * 1000)
            out.append(e)
        return {"clients": out}

    def cmd_getWiFiStatus(self, arg, c):
        return {"ssid": self.config["wifi_ssid"], "ip": "127.0.0.1", "rssi": -58, "connected": True}

    def cmd_getSDStatus(self, arg, c):
        n = 7948206080 if self.hooks["sd"] else 0
        return {"size": n // 1000000, "sizeBytes": n, "type": ""}

    def cmd_time(self, arg, c):
        w = self.wall()
        t = int(w) if w else int(time.monotonic() - self.t0)
        local = time.strftime("%Y-%m-%dT%H:%M:%S+00:00", time.gmtime(t))
        return {"time": t, "timeValid": w is not None, "synced": self.hooks["synced"], "timeZone": self.config["time_zone"], "local": local}

    def cmd_setTime(self, arg, c):
        if isinstance(arg, (int, float)) and not isinstance(arg, bool):
            arg = {"time": arg}
        if not isinstance(arg, dict) or ("time" not in arg and "timeZone" not in arg):
            raise Refused("invalid_argument", errno=1)
        t = arg.get("time")
        if t is not None and (not isinstance(t, int) or not 1735689600 <= t <= 2147483647):
            raise Refused("invalid_argument", errno=1)
        set_ = False
        if t is not None and not self.hooks["synced"]:
            self.time_offset = t - time.monotonic()
            set_ = True
        out = self.cmd_time({}, c)
        del out["local"]
        out["timeSet"] = set_
        return out

    def cmd_restart(self, arg, c):
        if self.session_active():
            raise Refused("session_active")
        rec = self.recording is not None
        if not self.restarting:
            self.restarting = True
            asyncio.get_running_loop().call_later(0.5, lambda: asyncio.ensure_future(self.do_restart()))
        return {"restarting": True, "recording": rec}

    async def do_restart(self):
        if self.recording:
            await self.cmd_recordingStop({}, None)
        self.down_until = time.monotonic() + 4
        self.drop_all()
        await asyncio.sleep(4)
        self.boot()

    def cmd_getDevices(self, arg, c):
        return {"devices": []}

    def cmd_serialCmd(self, arg, c):
        # The page must never send this; /_mock/log shows if it did.
        raise Refused("local_only", "Remote console is off")

    # ---- sockets ----
    def drop_all(self):
        for c in list(self.clients):
            c.ws.transport.abort()


DEV = None


def page_response(request):
    _, gz = build_page.build(minify=not ARGS.no_minify, dev=not ARGS.prod)
    etag = '"mock-%08x"' % zlib.crc32(gz)
    inm = request.headers.get("If-None-Match", "")
    hdr = Headers()
    hdr["Cache-Control"] = "no-cache"
    hdr["ETag"] = etag
    hdr["Connection"] = "close"
    if etag in [x.strip() for x in inm.split(",")]:
        return Response(304, "Not Modified", hdr)
    hdr["Content-Type"] = "text/html; charset=utf-8"
    hdr["Content-Encoding"] = "gzip"
    hdr["Content-Length"] = str(len(gz))
    return Response(200, "OK", hdr, gz)


def json_response(obj, status=200):
    body = json.dumps(obj, indent=1).encode()
    hdr = Headers()
    hdr["Content-Type"] = "application/json"
    hdr["Content-Length"] = str(len(body))
    hdr["Connection"] = "close"
    hdr["Cache-Control"] = "no-store"
    return Response(status, "OK", hdr, body)


def mock_hook(path, q):
    d = DEV
    one = {k: v[0] for k, v in q.items()}
    if path == "/_mock/state":
        return {"now": int(time.monotonic() * 1000), "mode": MODES[d.mode], "motor": d.motor, "stopLatched": d.stop_latched, "arousal": d.arousal, "clients": len(d.clients),
                "hooks": d.hooks, "lock": d.lock_state, "recording": d.recording and d.recording["name"],
                "plugins": [p["name"] for p in d.plugins], "pluginFiles": list(d.plugin_files),
                "removed": sorted(d.removed), "logs": {k: {"size": len(v), "crc32": "%08x" % zlib.crc32(v)} for k, v in d.logs.items()},
                "config": {k: v for k, v in d.config.items() if k != "wifi_key"}}
    if path == "/_mock/set":
        for k, v in one.items():
            if k == "mode":
                d.set_mode({"manual": 0, "auto": 1, "plugin": 2}[v])
            elif k == "motor":
                d.motor = int(v)
                d.motor_f = float(v)
            elif k == "arousal":
                d.arousal = float(v)
            elif k == "lock":
                d.lock_state = {"locked": v == "1", "reason": one.get("reason", "Session running") if v == "1" else ""}
                d.emit_event("lock_changed", int(v == "1"), **d.lock_state)
            elif k in ("sd", "slowcard", "race", "retake", "synced", "nostop"):
                d.hooks[k] = v == "1"
            elif k in ("button", "knob"):
                if not d.lock_state.get("locked"):
                    d.stop_latched = False
                    if k == "knob" and d.mode == 0:
                        d.motor = max(0, min(255, d.motor + int(one.get("delta", "10"))))
                        d.motor_f = float(d.motor)
            elif k == "busy":
                d.busy_until = time.monotonic() + int(v) / 1000
            elif k in ("corrupt", "slowlog"):
                d.hooks[k] = int(v)
            elif k == "fail_next":
                d.hooks["fail_next"] = v
            elif k == "time_valid":
                d.time_offset = (time.time() - time.monotonic()) if v == "1" else None
            elif k in ("reason", "delta"):
                pass
            else:
                return {"error": "unknown hook " + k}
        return {"ok": True}
    if path == "/_mock/drop":
        n = len(d.clients)
        d.drop_all()
        return {"dropped": n}
    if path == "/_mock/down":
        s = float(one.get("s", "5"))
        d.down_until = time.monotonic() + s
        n = len(d.clients)
        d.drop_all()
        return {"dropped": n, "downFor": s}
    if path == "/_mock/log":
        return {"counts": d.log_counts, "last": d.log_frames[-30:]}
    if path == "/_mock/reset_log":
        d.log_counts = {}
        d.log_frames = []
        return {"ok": True}
    return None


def process_request(connection, request):
    url = urlsplit(request.path)
    upgrade = "websocket" in request.headers.get("Upgrade", "").lower()
    if url.path.startswith("/_mock/"):
        out = mock_hook(url.path, parse_qs(url.query))
        return json_response(out) if out is not None else json_response({"error": "no such hook"}, 404)
    if time.monotonic() < DEV.down_until:
        return json_response({"error": "device restarting"}, 503)
    if url.path == "/":
        return None if upgrade else page_response(request)
    return json_response({"error": "not found"}, 404)


async def writer(c):
    while True:
        msg = await c.queue.get()
        if msg is None:
            await c.ws.close()
            return
        if "readings" in msg:
            c.pending_readings -= 1
        try:
            await c.ws.send(json.dumps(msg, separators=(",", ":")))
        except Exception:
            return


async def handler(ws):
    d = DEV
    # esp_http_server purges the least recently used socket when all four are taken.
    if len(d.clients) >= MAX_SOCKETS:
        lru = min(d.clients, key=lambda x: x.last_cmd or x.connected)
        lru.ws.transport.abort()
    c = Client(ws, d.next_id)
    d.next_id += 1
    d.clients.append(c)
    task = asyncio.ensure_future(writer(c))
    try:
        async for text in ws:
            if isinstance(text, bytes):
                continue
            await d.handle(c, text)
    except Exception:
        pass
    finally:
        if c in d.clients:
            d.clients.remove(c)
        task.cancel()


async def sim():
    d = DEV
    period = 1 / 35
    nxt = time.monotonic()
    while True:
        nxt += period
        await asyncio.sleep(max(0, nxt - time.monotonic()))
        if time.monotonic() < d.down_until:
            continue
        now = d.step()
        frame = None
        for c in d.clients:
            if not c.readings_ms or now < c.next_due:
                continue
            c.next_due = now + c.readings_ms - 5
            if c.pending_readings > 5:
                c.dropped += 1
                continue
            if frame is None:
                frame = d.reading(now)
            c.pending_readings += 1
            c.queue.put_nowait(frame)
        if int(now / 10000) != int((now - 29) / 10000):
            d.broadcast_system({"wifiStatus": {"ssid": d.config["wifi_ssid"], "ip": "127.0.0.1", "rssi": -58, "connected": True}})


async def main():
    global DEV
    DEV = Device()
    async with serve(handler, ARGS.host, ARGS.port, process_request=process_request, compression=None,
                     ping_interval=None, max_size=65536):
        print("mock device: http://%s:%d/  (page and WebSocket; %s build)"
              % (ARGS.host, ARGS.port, "production" if ARGS.prod else "development"), flush=True)
        await sim()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--no-minify", action="store_true", help="serve the page unminified")
    ap.add_argument("--prod", action="store_true", help="serve the firmware's (production) build of the page")
    ARGS = ap.parse_args()
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
