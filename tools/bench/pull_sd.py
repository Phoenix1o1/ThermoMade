#!/usr/bin/env python3
"""Copy the base's SD logs to the PC over the USB console, without taking the card out.

Uses the console commands `ls` and `cat` (base fw >= 0.9). `cat` sends hex lines
"D <offset> <hex> <crc32>": lines that fail the CRC (another task printed in between) are
dropped and the file is asked again from the first missing offset. Files already on the PC
with the same size are skipped, so a second run only fetches what grew.

    python tools/bench/pull_sd.py COM3                       # all of /log -> sd-logs/
    python tools/bench/pull_sd.py COM3 --out bench/2026-12-04 --only sim- events

About 1 MB in 3 minutes at 115200 baud. The port is opened with DTR/RTS low; on Windows the
FIRST open after plugging in can still reset the CYD (CH340), see docs/14-bench-test.md.
"""
import argparse
import binascii
import os
import sys
import time

import serial  # pip install pyserial


class Console:
    def __init__(self, port):
        self.p = serial.Serial()
        self.p.port, self.p.baudrate, self.p.timeout = port, 115200, 0.2
        self.p.dtr = self.p.rts = False   # do not reset the board
        self.p.open()
        self.p.dtr = self.p.rts = False
        self.buf = b""
        time.sleep(0.3)
        if b"rst:" in self.p.read(4096):   # it rebooted anyway: wait for the console
            print("note: the board rebooted when the port opened; waiting 8 s", file=sys.stderr)
            time.sleep(8)
            self.p.reset_input_buffer()

    def send(self, cmd):
        self.p.reset_input_buffer()
        self.buf = b""
        self.p.write((cmd + "\n").encode())

    def line(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            i = self.buf.find(b"\n")
            if i >= 0:
                l, self.buf = self.buf[:i], self.buf[i + 1:]
                return l.decode("ascii", "replace").strip()
            self.buf += self.p.read(4096)
        return None


def ls(con, d):
    con.send(f"ls {d}")
    out = []
    while True:
        l = con.line(5)
        if l is None:
            raise RuntimeError(f"no answer to 'ls {d}'")
        if l.startswith("LS "):
            parts = l.split()
            if len(parts) == 3:   # files only (a trailing 'dir' marks folders)
                out.append((parts[1].rsplit("/", 1)[-1], int(parts[2])))
        elif l.startswith("OK "):
            return out
        elif l.startswith("ERR"):
            raise RuntimeError(l)


def cat(con, path, tries=5):
    data, size = bytearray(), None
    for _ in range(tries):
        con.send(f"cat {path} {len(data)}")
        while True:
            l = con.line(5)
            if l is None:
                break   # timeout: ask again from where we are
            if l.startswith("ERR"):
                raise RuntimeError(l)
            if l.startswith("FILE ") and size is None:
                size = int(l.split()[-1])
            elif l.startswith("D "):
                parts = l.split()
                if len(parts) != 4:
                    break
                off, hx, crc = int(parts[1]), parts[2], int(parts[3], 16)
                try:
                    chunk = binascii.unhexlify(hx)
                except binascii.Error:
                    break
                if binascii.crc32(chunk) != crc or off != len(data):
                    break   # corrupted or out of order: re-request from len(data)
                data += chunk
            elif l.startswith("END "):
                if size is not None and len(data) >= size:
                    return bytes(data)
                break
        if size is not None and len(data) >= size:
            return bytes(data)
    raise RuntimeError(f"{path}: got {len(data)} of {size} bytes after {tries} tries")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port")
    ap.add_argument("--dir", default="/log", help="folder on the card (default /log)")
    ap.add_argument("--out", default="sd-logs", help="local folder (default sd-logs)")
    ap.add_argument("--only", nargs="*", help="only files whose name starts with one of these")
    a = ap.parse_args()

    os.makedirs(a.out, exist_ok=True)
    con = Console(a.port)
    files = ls(con, a.dir)
    if a.only:
        files = [f for f in files if any(f[0].startswith(p) for p in a.only)]
    total = 0
    for name, size in sorted(files):
        dst = os.path.join(a.out, name)
        if os.path.exists(dst) and os.path.getsize(dst) == size:
            print(f"skip  {name} ({size} B, already here)")
            continue
        t0 = time.time()
        data = cat(con, f"{a.dir.rstrip('/')}/{name}")
        with open(dst, "wb") as f:
            f.write(data)
        total += len(data)
        print(f"got   {name} ({len(data)} B, {time.time() - t0:.0f} s)")
    print(f"done: {total} B into {a.out}/")


if __name__ == "__main__":
    main()
