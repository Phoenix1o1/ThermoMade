#!/usr/bin/env python3
"""Copy a file from the PC to the base's SD card over the USB console (base fw >= 0.10).

Mainly for firmware images: the base flashes itself from /fw/base_cyd.bin (`update`), and the
room node downloads /fw/<image>.bin from the base (`node ota`), so with this tool both can be
updated without the laptop joining the base's Wi-Fi and without taking the card out.

    python tools/bench/push_sd.py COM3 firmware/.pio/build/heltec8_sht31/firmware.bin
        # -> /fw/heltec8_sht31.bin (name taken from the build folder)
    python tools/bench/push_sd.py COM3 firmware/.pio/build/base_cyd/firmware.bin --then update
    python tools/bench/push_sd.py COM3 firmware/.pio/build/heltec8_sht31/firmware.bin --then "node ota"
    python tools/bench/push_sd.py COM3 page.html --to /www/index.html

Protocol: 'put <path> <size>' -> READY; 'P <offset> <hex> <crc32>' -> OK <next> (a line that
fails is sent again); 'putend <crc32>' -> DONE. The file is written as <path>.part and renamed
only when its size and CRC match. Under Git Bash set MSYS_NO_PATHCONV=1 (it rewrites /fw/...).
About 4 KB/s at 115200 baud (a node image in ~2 min).
"""
import argparse
import binascii
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pull_sd import Console  # noqa: E402  (same port handling: DTR/RTS low)

CHUNK = 256


def target_name(path):
    parts = os.path.normpath(os.path.abspath(path)).split(os.sep)
    if os.path.basename(path) == "firmware.bin" and len(parts) >= 2:
        return f"/fw/{parts[-2]}.bin"
    return f"/fw/{os.path.basename(path)}"


def expect(con, prefix, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        l = con.line(end - time.time())
        if l is None:
            break
        if l.startswith(prefix) or l.startswith("ERR"):
            return l
    return None


def push(con, src, dst):
    data = open(src, "rb").read()
    con.send(f"put {dst} {len(data)}")
    r = expect(con, "READY")
    if not r or not r.startswith("READY"):
        raise RuntimeError(f"put refused: {r}")
    t0, off = time.time(), 0
    while off < len(data):
        chunk = data[off:off + CHUNK]
        line = f"P {off} {chunk.hex()} {binascii.crc32(chunk):08x}"
        for attempt in range(5):
            con.p.write((line + "\n").encode())
            r = expect(con, "OK ")
            if r and r == f"OK {off + len(chunk)}":
                break
            if r and r.startswith("ERR offset"):   # resync on the base's position
                off = int(r.split()[-1]) - len(chunk)
                break
        else:
            raise RuntimeError(f"chunk at {off} failed: {r}")
        off += len(chunk)
        if off // CHUNK % 64 == 0 or off >= len(data):
            rate = off / max(time.time() - t0, 0.1) / 1024
            print(f"\r  {off}/{len(data)} bytes, {rate:.1f} KB/s", end="", flush=True)
    print()
    con.send(f"putend {binascii.crc32(data):08x}")
    r = expect(con, "DONE", 10)
    if not r or not r.startswith("DONE"):
        raise RuntimeError(f"final check failed: {r}")
    print(r)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port")
    ap.add_argument("file")
    ap.add_argument("--to", help="path on the card (default /fw/<build env>.bin)")
    ap.add_argument("--then", help="console command to run afterwards, e.g. update or 'node ota'")
    a = ap.parse_args()
    con = Console(a.port)
    con.p.timeout = 0.005   # one reply per line: a long read timeout would dominate (0.9 -> ~4 KB/s)
    dst = a.to or target_name(a.file)
    print(f"{a.file} -> {dst}")
    push(con, a.file, dst)
    if a.then:
        con.send(a.then)
        end = time.time() + 8
        while time.time() < end:
            l = con.line(end - time.time())
            if l:
                print(l)
    return 0


if __name__ == "__main__":
    sys.exit(main())
