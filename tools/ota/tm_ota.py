#!/usr/bin/env python3
"""TermoMade over-the-air updates from a laptop joined to the base's Wi-Fi (no internet needed).

First enable updates ON THE THERMOSTAT: SISTEMA -> AGGIORNA FW (or `ota` on its USB console).
The window lasts 10 minutes; every command below is refused outside it.

  python tools/ota/tm_ota.py status
  python tools/ota/tm_ota.py base  firmware/.pio/build/base_cyd/firmware.bin   # direct upload, restarts the base
  python tools/ota/tm_ota.py put   <file> [--dir fw|www]                        # copy a file to the SD card
  python tools/ota/tm_ota.py node  firmware/.pio/build/heltec8_sht31/firmware.bin
        # = put as /fw/heltec8_sht31.bin (name from the build folder) + ask the node to update
  python tools/ota/tm_ota.py basesd [/fw/base_cyd.bin]                          # base flashes itself from SD
  python tools/ota/tm_ota.py ls [/log]  |  get /log/2026-12-05.csv [out]        # browse / download logs

Options: --host 192.168.4.1 (default). Standard library only.
"""
import argparse
import json
import os
import sys
import time
import urllib.parse
import urllib.request
import uuid


def call(host, method, path, data=None, headers=None, timeout=30):
    req = urllib.request.Request(f"http://{host}{path}", data=data, method=method, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def show(status, body):
    try:
        j = json.loads(body)
        print(f"HTTP {status}: {j.get('msg', j)}")
        return bool(j.get("ok", status == 200))
    except ValueError:
        print(f"HTTP {status}: {body[:200]!r}")
        return status == 200


def multipart(field, filename, payload):
    b = uuid.uuid4().hex
    head = (f"--{b}\r\nContent-Disposition: form-data; name=\"{field}\"; filename=\"{filename}\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n").encode()
    return head + payload + f"\r\n--{b}--\r\n".encode(), {"Content-Type": f"multipart/form-data; boundary={b}"}


def cmd(host, **fields):
    data = urllib.parse.urlencode(fields).encode()
    return show(*call(host, "POST", "/api/cmd", data, {"Content-Type": "application/x-www-form-urlencoded"}))


def put(host, path, name=None, folder="fw"):
    name = name or os.path.basename(path)
    payload = open(path, "rb").read()
    body, hdr = multipart("file", name, payload)
    print(f"uploading {path} ({len(payload)} bytes) as /{folder}/{name} ...")
    return show(*call(host, "POST", f"/api/upload?dir={folder}", body, hdr, timeout=300))


def image_name(path):
    """firmware/.pio/build/<env>/firmware.bin -> <env>.bin"""
    parts = os.path.normpath(os.path.abspath(path)).split(os.sep)
    if os.path.basename(path) == "firmware.bin" and len(parts) >= 2:
        return parts[-2] + ".bin"
    return os.path.basename(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=["status", "base", "put", "node", "basesd", "ls", "get"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--host", default="192.168.4.1")
    ap.add_argument("--dir", default="fw", choices=["fw", "www"])
    a = ap.parse_args()
    h = a.host

    if a.action == "status":
        st, body = call(h, "GET", "/api/status")
        if st != 200:
            return show(st, body)
        j = json.loads(body)
        print(f"base fw {j.get('fw')}  update window {j.get('ota_left_s')} s  trial {j.get('fw_trial')}")
        print(f"status: {j.get('status_txt')}  | {j.get('info_txt')}")
        print(f"node: {j.get('node_info')}")
        return True
    if a.action == "base":
        payload = open(a.args[0], "rb").read()
        body, hdr = multipart("firmware", "firmware.bin", payload)
        print(f"uploading {a.args[0]} ({len(payload)} bytes) to the base ...")
        return show(*call(h, "POST", "/api/update", body, hdr, timeout=300))
    if a.action == "put":
        return put(h, a.args[0], folder=a.dir)
    if a.action == "node":
        name = image_name(a.args[0])
        if not put(h, a.args[0], name=name):
            return False
        print(f"asking the room node to fetch /fw/{name} (after its next report, <= 30 s) ...")
        ok = cmd(h, c="node_ota")
        if ok:
            for _ in range(24):   # watch the node's firmware version change
                time.sleep(5)
                st, body = call(h, "GET", "/api/status")
                if st == 200:
                    ni = json.loads(body).get("node_info") or {}
                    print(f"  node fw {ni.get('fw')} boot {ni.get('boot')}")
        return ok
    if a.action == "basesd":
        return cmd(h, c="fw_sd", path=a.args[0] if a.args else "/fw/base_cyd.bin")
    if a.action == "ls":
        st, body = call(h, "GET", "/api/files?dir=" + urllib.parse.quote(a.args[0] if a.args else "/log"))
        if st != 200:
            return show(st, body)
        for f in json.loads(body)["files"]:
            print(f"{f['size']:>10}  {f['name']}{'/' if f['dir'] else ''}")
        return True
    if a.action == "get":
        st, body = call(h, "GET", "/api/file?path=" + urllib.parse.quote(a.args[0]), timeout=120)
        if st != 200:
            return show(st, body)
        out = a.args[1] if len(a.args) > 1 else os.path.basename(a.args[0])
        open(out, "wb").write(body)
        print(f"saved {out} ({len(body)} bytes)")
        return True
    return False


if __name__ == "__main__":
    sys.exit(0 if main() else 1)
