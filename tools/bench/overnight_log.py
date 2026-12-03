#!/usr/bin/env python3
"""Overnight bench log from the base's USB console (docs/14-bench-test.md).

Opens the port WITHOUT resetting the board (DTR/RTS low), asks `status` every --every seconds,
keeps every console line in <out>.log and one summary row per status in <out>.csv:

    pc_time, mode, period, sp, t_ctrl, src, u, i, valve, reason, relay, lockout_s, billed_min,
    pulses, alarms, sim_h, sim_air, sim_sensor, sim_mass, sim_ret, sim_out, sim_w, sim_open_min,
    sim_kwh, real_room

Spontaneous lines ([sim], [log], events...) are kept in the .log too. Stop with Ctrl+C.
The SD card keeps its own, finer log (/log/sim-YYYY-MM-DD.csv): this one is the PC-side backup
and works without an SD card.

    python tools/bench/overnight_log.py COM23
    python tools/bench/overnight_log.py COM23 --start real --offset -20   # also starts the sim
"""
import argparse
import csv
import datetime as dt
import re
import sys
import time

import serial  # pip install pyserial

FIELDS = ["pc_time", "mode", "period", "sp", "t_ctrl", "src", "u", "i", "valve", "reason", "relay",
          "lockout_s", "billed_min", "pulses", "alarms", "sim_h", "sim_air", "sim_sensor", "sim_mass",
          "sim_ret", "sim_out", "sim_w", "sim_open_min", "sim_kwh", "real_room"]

PATTERNS = [
    (re.compile(r"^mode\s+(\S+)\s+period (\S+).*?sp ([-\d.]+)"), ["mode", "period", "sp"]),
    (re.compile(r"^temp\s+(\S+) ([-\d.]+)"), ["src", "t_ctrl"]),
    (re.compile(r"^pi\s+u ([-\d.]+)\s+P [-\d.]+\s+I ([-\d.]+)"), ["u", "i"]),
    (re.compile(r"^valve\s+(\S+) \(([^)]*)\).*?lockout (\d+) s\s+relay (\S+)"),
     ["valve", "reason", "lockout_s", "relay"]),
    (re.compile(r"^today\s+([\d.]+) min open, (\d+) pulses"), ["billed_min", "pulses"]),
    (re.compile(r"^alarms (0x[0-9A-Fa-f]+)"), ["alarms"]),
    (re.compile(r"^SIM\s+([\d.]+) h, ambient .*?, air ([-\d.]+) sensor ([-\d.]+) mass ([-\d.]+) "
                r"return ([-\d.]+) out ([-\d.]+) C, ([-\d.]+) W, valve \S+, open (\d+) min, "
                r"([-\d.]+) kWh, real room (?:\(stale\) )?([-\d.]+)"),
     ["sim_h", "sim_air", "sim_sensor", "sim_mass", "sim_ret", "sim_out", "sim_w", "sim_open_min",
      "sim_kwh", "real_room"]),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port")
    ap.add_argument("--every", type=float, default=60.0, help="seconds between 'status' requests")
    ap.add_argument("--out", default=None, help="file name without extension (default bench-<date>)")
    ap.add_argument("--start", choices=["real", "synth"], help="send 'sim start ...' first")
    ap.add_argument("--offset", type=float, help="send 'sim offset K' first (REAL ambient)")
    a = ap.parse_args()

    out = a.out or dt.datetime.now().strftime("bench-%Y%m%d-%H%M")
    port = serial.Serial()
    port.port, port.baudrate, port.timeout = a.port, 115200, 0.2
    port.dtr = port.rts = False          # do not reset the board
    port.open()
    port.dtr = port.rts = False

    def send(cmd):
        port.write((cmd + "\n").encode())

    if a.offset is not None:
        send(f"sim offset {a.offset}")
        time.sleep(0.5)
    if a.start:
        send(f"sim start {a.start}")
        time.sleep(0.5)

    with open(out + ".log", "a", encoding="utf-8") as log, open(out + ".csv", "a", newline="") as fcsv:
        w = csv.DictWriter(fcsv, FIELDS)
        if fcsv.tell() == 0:
            w.writeheader()
        print(f"logging to {out}.log / {out}.csv, status every {a.every:.0f} s, Ctrl+C to stop")
        row, buf, next_ask = None, b"", 0.0
        while True:
            now = time.time()
            if now >= next_ask:
                if row:
                    w.writerow(row)
                    fcsv.flush()
                    print(f"{row['pc_time']}  {row.get('t_ctrl', '?')} C sp {row.get('sp', '?')}  "
                          f"u {row.get('u', '?')}  valve {row.get('valve', '?')}  "
                          f"sim out {row.get('sim_out', '-')}  open {row.get('sim_open_min', '-')} min")
                row = {"pc_time": dt.datetime.now().isoformat(timespec="seconds")}
                send("status")
                next_ask = now + a.every
            buf += port.read(512)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").rstrip("\r")
                log.write(f"{dt.datetime.now().isoformat(timespec='seconds')} {line}\n")
                if line.startswith("["):
                    print(line)
                for rx, keys in PATTERNS:
                    m = rx.match(line)
                    if m and row is not None:
                        row.update(zip(keys, m.groups()))
            log.flush()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(0)
