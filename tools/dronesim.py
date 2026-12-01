#!/usr/bin/env python3
"""Drive a DroneSim board (a Waveshare ESP32-C5-Touch-LCD-2.8 with this
repository's firmware) over USB. THIS MAKES THE BOARD TRANSMIT labelled
synthetic test signals: bench use only.

    python3 tools/dronesim.py --port /dev/cu.usbmodemXXXX status
    python3 tools/dronesim.py --port ... on wifi_beacon --for 20 --channel 6
    python3 tools/dronesim.py --port ... on ble_coded --for 30 --power high --log /tmp/dronesim.log
    python3 tools/dronesim.py --port ... tap 120 60        # as a finger at x 120, y 60
    python3 tools/dronesim.py --port ... off

Give --port or --serial (the board's USB serial number). There is no default:
another project may run on the same kind of board. A board whose firmware name
does not start with "dronesim" is refused.

"on" stays until the board says the run is over, and ends with the board told to
stop: at the end of the time, at an error, at Ctrl-C and at a kill. The board
ends each run by its own clock as well. "Off" here is the board's own answer;
nothing in this program measures the air. Needs pyserial.
"""
import argparse
import atexit
import json
import signal
import sys
import time

import serial
from serial.tools import list_ports

MODES = ("wifi_beacon", "wifi_nan", "ble_legacy", "ble_extended", "ble_coded", "french", "wifi_link_lab", "video_analog")
MAX_ON_S = 120  # the board refuses more


class Board:
    def __init__(self, port, log=None):
        s = serial.Serial(port=None, baudrate=115200, timeout=0.1)
        # Opening the port must not reset the board. The USB serial unit resets
        # the chip when RTS is on with DTR off, so both go on before the port
        # opens and RTS comes off first .
        s.dtr = s.rts = True
        s.port = port
        s.open()
        s.rts = False
        s.dtr = False
        self.s, self.log, self.pending, self.sending = s, log, bytearray(), False

    def note(self, what, r=None):
        line = "%s %s %s" % (time.strftime("%Y-%m-%dT%H:%M:%S"), what, json.dumps(r, sort_keys=True) if r else "")
        print(line, flush=True)
        if self.log:
            with open(self.log, "a") as f:
                f.write(line + "\n")

    def lines(self, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.pending.extend(self.s.read(4096))
            while b"\n" in self.pending:
                line, _, rest = self.pending.partition(b"\n")
                self.pending = bytearray(rest)
                try:
                    r = json.loads(line)
                except (ValueError, UnicodeDecodeError):
                    continue
                if isinstance(r, dict) and "event" in r:
                    yield r

    def ask(self, cmd, want, seconds=4):
        """Send one command; return the first answer whose event is in want."""
        self.s.reset_input_buffer()
        self.pending.clear()
        self.s.write((json.dumps(cmd) + "\n").encode())
        for r in self.lines(seconds):
            if not str(r.get("firmware", "")).startswith("dronesim"):
                sys.exit("this is not a DroneSim board: it says firmware %r" % r.get("firmware"))
            if r["event"] in want:
                return r
        return None

    def off(self):
        r = self.ask({"cmd": "stop"}, ("stopped",))
        self.sending = False
        ok = bool(r) and r.get("mode") == "idle"
        self.note("OFF" if ok else "OFF NOT CONFIRMED", r)
        return ok


def brief(r):
    keys = ("event", "mode", "channel", "video_fields", "video_slips", "video_late_max_ns", "video_end", "wifi_requested_dbm", "ble_requested_dbm", "remaining_ms", "started_by", "wifi_tx_accepted", "errors")
    return {k: r.get(k) for k in keys}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--serial", help="the board's USB serial number, in place of --port")
    ap.add_argument("--log", help="append each ON and OFF to this file")
    sub = ap.add_subparsers(dest="what", required=True)
    sub.add_parser("status")
    sub.add_parser("off")
    on = sub.add_parser("on")
    on.add_argument("mode", choices=MODES)
    on.add_argument("--for", dest="on_s", type=int, default=20, help="whole seconds, 1 to %d (default 20)" % MAX_ON_S)
    on.add_argument("--channel", type=int, choices=(6, 36), default=6, help="Wi-Fi modes only")
    on.add_argument("--power", choices=("low", "high"), default="low", help="low: Wi-Fi 2 dBm, BLE -12 dBm. high: 10 and 0 dBm")
    on.add_argument("--mhz", type=int, default=5800, help="video_analog only: 5740 to 5860 in steps of 20")
    on.add_argument("--dev-khz", type=int, default=4000, help="video_analog only: swing from sync tip to white")
    bench = sub.add_parser("video-bench", help="the video's timing with nothing sent")
    bench.add_argument("--fields", type=int, default=50)
    tap = sub.add_parser("tap")
    tap.add_argument("x", type=int)
    tap.add_argument("y", type=int)
    a = ap.parse_args()

    port = a.port
    if not port:
        if not a.serial:
            ap.error("give --port or --serial")
        found = [p.device for p in list_ports.comports() if (p.serial_number or "").upper() == a.serial.upper()]
        if len(found) != 1:
            sys.exit("found %s with serial number %s" % (found or "no port", a.serial))
        port = found[0]
    rig = Board(port, a.log)

    def end(*_):
        if rig.sending:
            rig.off()
        sys.exit(1)

    signal.signal(signal.SIGTERM, end)
    signal.signal(signal.SIGINT, end)
    atexit.register(lambda: rig.sending and rig.off())

    if a.what == "status":
        r = rig.ask({"cmd": "status"}, ("tx_status",))
        if not r:
            sys.exit("no answer")
        print(json.dumps(r, indent=1, sort_keys=True))
    elif a.what == "video-bench":
        r = rig.ask({"cmd": "video_bench", "fields": a.fields}, ("video_bench", "command_rejected"), 15)
        if not r or r["event"] != "video_bench":
            sys.exit("no answer" if not r else "refused")
        print(json.dumps({k: v for k, v in r.items() if k.startswith("video_")}, indent=1, sort_keys=True))
    elif a.what == "off":
        sys.exit(0 if rig.off() else 1)
    elif a.what == "tap":
        r = rig.ask({"cmd": "tap", "x": a.x, "y": a.y}, ("started", "stopped", "options", "command_rejected", "tx_error"))
        if not r:
            sys.exit("no answer")
        rig.note("TAP %d %d" % (a.x, a.y), brief(r))
        sys.exit(0 if r["event"] not in ("command_rejected", "tx_error") else 1)
    else:
        if not 1 <= a.on_s <= MAX_ON_S:
            ap.error("--for must be 1 to %d" % MAX_ON_S)
        high = a.power == "high"
        cmd = {"cmd": "start", "mode": a.mode, "channel": a.channel, "duration_s": a.on_s,
               "wifi_dbm": 10 if high else 2, "ble_dbm": 0 if high else -12}
        if a.mode == "video_analog":
            cmd = {"cmd": "start", "mode": a.mode, "duration_s": a.on_s, "mhz": a.mhz, "dev_khz": a.dev_khz}
        rig.sending = True  # from here on, every way out tells the board to stop
        r = rig.ask(cmd, ("started", "command_rejected", "tx_error"))
        if not r or r["event"] != "started":
            rig.note("ON REFUSED", brief(r) if r else None)
            rig.off()
            sys.exit(1)
        rig.note("ON", brief(r))
        over = None
        for r in rig.lines(a.on_s + 5):
            if r["event"] in ("timeout_stopped", "stopped", "tx_error"):
                over = r
                break
        ok = rig.off() and bool(over) and over["event"] == "timeout_stopped"
        if not ok:
            rig.note("RUN DID NOT END AS PLANNED", brief(over) if over else None)
        sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
