#!/usr/bin/env python3
"""Serve the base station's web page (firmware/src/base/web_page.h) with a fake JSON API, to try
the page on a PC or phone without hardware:  python3 mock_server.py [port] [--boot]  ->  http://localhost:8080
The fake keeps a little state so buttons visibly work. It is NOT the firmware's logic.
--boot: the first two /api/status polls answer 503 "starting" (as the base does while it boots).
Mock-only commands (POST /api/cmd c=...): nosensor v=0|1, window v=0|1, held v=0|1, ota (open the
10-min upload window), starting (next poll answers 503)."""
import email, json, math, os, re, sys, tempfile, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "..", "firmware", "src", "base", "web_page.h")
PAGE = re.search(r'R"HTML\((.*)\)HTML"', open(SRC, encoding="utf-8").read(), re.S).group(1)
SD = tempfile.mkdtemp(prefix="tm_mock_sd_")   # uploads land here: SD/fw, SD/www
for d in ("log", "fw", "www"):
    os.makedirs(os.path.join(SD, d), exist_ok=True)
FAKE = {"/log": [("2026-12-03.csv", 81234), ("2026-12-04.csv", 80310), ("2026-12-05.csv", 23456),
                 ("events.txt", 2048), ("sim-2026-12-04.csv", 152000)],
        "/fw": [("heltec8_sht31.bin", 412345)], "/www": []}

ST = dict(t=19.6, t_room=19.55, rh=41.0, t_base=19.64, offset=1.38, sp=20.0, u=0.213, p=0.24, i=0.18, dew=6.1,
          src="FUSED", mode=0, period=0, heating=True, valve=True, reason="PULSE", next_s=102, lock_s=0,
          boost=False, boost_left_s=0, arrival=False, arrival_left_s=0, preheat=False, override=False,
          waiting=False, limp=False, limp_level=-1, limp_max=0.3, alarms=0, humidity=1, time_valid=False, unix=0, hh=0, mm=0,
          billed_s=2040, pulses=9, node=True, node_age_s=12, rssi=-61, light=37, sd=True, relay=True,
          sched_day=390, sched_night=1350, scr_timeout=30, scr_max=180, scr_min=12, scr_auto=1,
          profile=1, pairing=False, ota_left_s=0, sim=None,
          held=False, window=False, window_left_s=0, limp_profile=False, profile_slots=31,
          node_info=dict(fw="0.4", bat_mv=3890, bat_pct=72, low_bat=False, sensor_err=False, err_streak=0, err_total=3, rtc=True),
          chip_c=47.5, cpu_mhz=240, led=dict(en=1, br=40, per=4000, pul=60, idle=1, dim=1, state="heating"),
          eco_cpu=1, tx_dbm=8.5, ret_at=0, ret_on=False, ret_lead=18, net="off", fw="0.11", uptime_s=11520, reset="power-on",
          _ota_until=0.0, _window_until=0.0, _starting=0)
PARAMS = [dict(name="sp_comfort", label="Temperatura giorno", value=20, unit="C", step=0.5, kind=0),
          dict(name="kp", label="Reattivita (per grado)", value=0.6, unit="1/C", step=0.05, kind=0),
          dict(name="arrival_force_min", label="ARRIVO: minuti a tutta", value=60, unit="min", step=15, kind=0),
          dict(name="recovery_arrival", label="Risalita dopo ARRIVO", value=2, unit="0=ECO 1=VELOCE 2=BILANCIATA", step=1, kind=1)]
NET = dict(state="off", txt="Spenta", err="", ssid="", host="", dev="termomade", en=False, ready=False, port=8883, rssi=0, ch=1,
           online_s=0, retry_s=0, sent_kb=0, w0="", w1="", w2="", heap=142000, heap_min=118000, heap_big=96000)
LOG = []


def net_set(q):
    a = q.get("a")
    if a in ("on", "off"):
        NET["en"] = a == "on"
    elif a == "wifi":
        if q.get("pass") and not 8 <= len(q["pass"]) <= 63:
            return False, "password: 8 to 63 characters"
        NET["w" + q["slot"]] = q.get("ssid", "")
    elif a == "vps":
        if "BEGIN CERTIFICATE" not in q.get("text", ""):
            return False, "certificate missing"
        NET.update(host=re.search(r"host\s*=\s*(\S+)", q["text"]).group(1), ready=True)
    elif a == "host":
        if not re.fullmatch(r"[A-Za-z0-9.-]+", q.get("host", "")):
            return False, "bad address"
        NET.update(host=q["host"], port=int(q["port"]))
    else:
        return False, "bad request"
    up = NET["en"] and NET["w0"] and NET["ready"]
    NET.update(state="online" if up else "no_wifi_configured" if NET["en"] else "off", ssid=NET["w0"] if up else "",
               rssi=-71 if up else 0, txt="Collegata al server" if up else "Manca il Wi-Fi: pagina 192.168.4.1" if NET["en"] else "Spenta",
               sent_kb=412 if up else 0)
    ST["net"] = NET["state"]
    return True, "saved"


def mmss(s):
    return f"{s // 3600}h{s % 3600 // 60:02d}" if s >= 3600 else f"{s // 60}:{s % 60:02d}"


def texts(s):
    """Rough port of status_text.cpp (statusLine / infoLine): enough to exercise the page."""
    if not s["heating"]:
        st = ("Spento: premi AUTO per riaccendere", "dim")
    elif s["window"]:
        st = ("Finestra aperta? Pausa ancora " + mmss(s["window_left_s"]), "accent")
    elif s["limp"]:
        st = ("Senza sensori: valvola chiusa", "dim") if s["u"] <= 0 else \
             (("Manuale" if s["limp_level"] >= 0 else "Stima") + f": aperta il {s['u'] * 100:.0f}% del tempo", "normal")
    elif s["arrival"]:
        st = ("Arrivo: riscaldo al massimo, " + mmss(s["arrival_left_s"]), "accent")
    elif s["valve"]:
        st = ("Riscaldamento: chiude tra " + mmss(s["next_s"]), "accent") if s["next_s"] >= 0 else ("Riscaldamento continuo", "accent")
    elif s["next_s"] < 0:
        st = ("VIA: premi ARRIVO quando torni", "dim") if s["mode"] == 3 else ("Nessuna richiesta di calore", "dim")
    else:
        st = ("In pausa: riscalda tra " + mmss(s["next_s"]), "normal")
    a = s["alarms"]
    if s["sim"]:
        info = (f"SIMULAZIONE  fuori {s['sim']['out']:.1f} C", "sim")
    elif s["limp"]:
        info = ("Nessun sensore valido: livello manuale", "alarm")
    elif s["window"]:
        info = ("Tocca qui per riprendere il riscaldamento", "action")
    elif s["held"]:
        info = ("Sensore muto: uso l'ultimo valore", "alarm")
    elif a & 1:
        info = ("Sensore stanza non risponde", "alarm")
    elif a & 64:
        info = ("Superato il limite giornaliero", "alarm")
    elif s["humidity"] == 4:
        info = ("Vapore (cucina/doccia): arieggiare 5 min", "advice")
    elif s["humidity"] == 3:
        info = ("Aria umida: arieggiare 5-10 min", "advice")
    elif s["humidity"] == 2:
        info = ("Aria secca: umidificare", "advice")
    else:
        info = ("", "normal")
    return dict(status_txt=st[0], status_tone=st[1], info_txt=info[0], info_tone=info[1])


def history(hours):
    """Fake 2-min history: night setback, morning recovery with pulses (shape only, not the firmware)."""
    n = int(hours * 30)
    group = max(1, -(-n // 240))
    now = ST["unix"] + int(time.time() - ST["_set_at"]) if ST["time_valid"] else 0
    t, sp, v = [], [], []
    for p in range(n // group):
        age_min = (n - p * group) * 2
        hod = ((now or 1794256920) / 60 - age_min) / 60 % 24
        s = 20.0 if 6.5 <= hod < 22.5 else 18.5
        tt = s - 0.4 + 0.3 * math.sin(age_min / 25.0)
        t.append(round(tt, 2) if age_min < 40 * 60 else None)
        sp.append(s if age_min < 40 * 60 else None)
        v.append(100 if (age_min // 2) % 9 < 2 and tt < s else 0)
    return dict(step_s=120 * group, now=now, t=t, sp=sp, v=v)


def list_dir(d):
    files = {n: sz for n, sz in FAKE.get(d, [])}
    real = os.path.join(SD, d.strip("/"))
    for n in os.listdir(real):
        files[n] = os.path.getsize(os.path.join(real, n))
    return [dict(name=n, size=sz, dir=False) for n, sz in files.items()]


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def out(self, code, ctype, body, extra=None):
        b = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(b)

    def js(self, obj, code=200):
        self.out(code, "application/json", json.dumps(obj))

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path == "/":
            custom = os.path.join(SD, "www", "index.html")
            if os.path.exists(custom) and q.get("builtin") != "1":
                return self.out(200, "text/html; charset=utf-8", open(custom, "rb").read())
            return self.out(200, "text/html; charset=utf-8", PAGE)
        if u.path == "/api/status":
            if ST["_starting"] > 0:
                ST["_starting"] -= 1
                return self.js(dict(ok=False, msg="starting"), 503)
            now = time.time()
            if ST["time_valid"]:
                lt = time.localtime(ST["unix"] + int(now - ST["_set_at"]))
                ST["hh"], ST["mm"] = lt.tm_hour, lt.tm_min
            ST["ota_left_s"] = max(0, int(ST["_ota_until"] - now))
            ST["window_left_s"] = max(0, int(ST["_window_until"] - now))
            if ST["window"] and not ST["window_left_s"]:
                ST["window"] = False
            out = {k: v for k, v in ST.items() if not k.startswith("_")}
            out.update(texts(ST))
            return self.js(out)
        if u.path == "/api/history":
            h = min(48.0, max(1.0, float(q.get("h", "6"))))
            return self.js(history(h))
        if u.path == "/api/net":
            return self.js(NET)
        if u.path == "/api/params":
            return self.js(PARAMS)
        if u.path == "/api/files":
            d = q.get("dir", "/log")
            if d not in FAKE:
                return self.js(dict(ok=False, msg="bad dir"), 400)
            return self.js({"dir": d, "files": list_dir(d)})
        if u.path == "/api/file":
            p = q.get("path", "")
            d, _, name = p.rpartition("/")
            if d not in FAKE or not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
                return self.out(404, "text/plain", "not found")
            real = os.path.join(SD, d.strip("/"), name)
            body = open(real, "rb").read() if os.path.exists(real) else \
                (b"time,t,sp,valve\n00:00,19.5,18.5,0\n" if name in dict(FAKE[d]) else None)
            if body is None:
                return self.out(404, "text/plain", "not found")
            return self.out(200, "application/octet-stream", body,
                            {"Content-Disposition": f'attachment; filename="{name}"'})
        if u.path == "/_log":
            return self.js(LOG)
        self.out(404, "text/plain", "not found")

    def multipart_file(self, body):
        """(filename, bytes) of the first file part of a multipart/form-data body."""
        msg = email.message_from_bytes(b"Content-Type: " + self.headers["Content-Type"].encode() + b"\r\n\r\n" + body)
        for part in msg.walk():
            if part.get_filename():
                return part.get_param("name", header="content-disposition"), part.get_filename(), part.get_payload(decode=True)
        return None, None, b""

    def do_POST(self):
        u = urlparse(self.path)
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if u.path == "/api/update":
            LOG.append([u.path, {"bytes": len(body)}])
            if ST["ota_left_s"] <= 0:
                return self.js(dict(ok=False, msg="update not enabled: SISTEMA -> AGGIORNA FW on the thermostat"), 400)
            return self.js(dict(ok=b"\xe9" in body[:400], msg="mock"))
        if u.path == "/api/upload":
            d = parse_qs(u.query).get("dir", [""])[0]
            field, name, data = self.multipart_file(body)
            LOG.append([u.path, {"dir": d, "name": name, "field": field, "bytes": len(data or b"")}])
            if ST["ota_left_s"] <= 0:
                return self.js(dict(ok=False, msg="uploads not enabled: SISTEMA -> AGGIORNA FW"), 403)
            if d not in ("fw", "www") or field != "file" or not name or not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
                return self.js(dict(ok=False, msg="bad dir or file name"), 400)
            open(os.path.join(SD, d, name), "wb").write(data)
            return self.js(dict(ok=True, msg=f"saved /{d}/{name} ({len(data)} B)"))
        q = {k: v[0] for k, v in parse_qs(body.decode()).items()}
        LOG.append([u.path, q])
        ok, msg = True, "queued"
        if u.path == "/api/net":
            ok, msg = net_set(q)
        elif u.path == "/api/set":
            p = next((p for p in PARAMS if p["name"] == q.get("name")), None)
            ok = p is not None
            if ok:
                p["value"] = float(q["value"])
                msg = "queued (clamped to the allowed range)"
            else:
                msg = "unknown parameter"
        elif u.path == "/api/cmd":
            c, v = q.get("c"), float(q.get("v", 0))
            if c == "mode":
                ST.update(mode=int(v), sp={0: 20.0, 1: 20.0, 2: 18.5, 3: 7.0, 4: 7.0}[int(v)], arrival=False, heating=int(v) != 4)
            elif c == "sp":
                ST["sp"] = min(25.0, max(5.0, v))
            elif c == "limp":
                ST.update(limp_level=v, u=max(0.0, v) if v >= 0 else 0.15)
            elif c == "nosensor":   # mock only: simulate total sensor loss (LIMP) / recovery
                ST.update(limp=bool(v), u=0.15, limp_level=-1, alarms=4 if v else 0, t=None if v else 19.6)
            elif c == "window":     # mock only: open-window pause
                ST.update(window=bool(v), _window_until=time.time() + 900 if v else 0)
            elif c == "held":       # mock only: old held reading
                ST["held"] = bool(v)
            elif c == "ota":        # mock only: SISTEMA -> AGGIORNA FW
                ST["_ota_until"] = time.time() + 600
                ST["ota_left_s"] = 600
            elif c == "starting":   # mock only: next poll answers 503
                ST["_starting"] = 1
            elif c == "window_resume":
                ok = ST["window"]
                ST.update(window=False, _window_until=0)
                msg = "queued" if ok else "no window pause"
            elif c == "led":
                for k in ("en", "br", "per", "pul", "idle", "dim"):
                    if k in q:
                        ST["led"][k] = int(float(q[k]))
            elif c == "power":
                if "eco" in q:
                    ST["eco_cpu"] = int(float(q["eco"]) != 0)
                if "tx" in q:
                    tx = float(q["tx"])
                    ok = 2 <= tx <= 19.5
                    if ok:
                        ST["tx_dbm"] = tx
            elif c in ("node_ota", "fw_sd"):
                ok = ST["ota_left_s"] > 0
                msg = "queued" if ok else "update window closed: SISTEMA -> AGGIORNA FW"
            elif c == "reset_learning":
                ok = 1 <= int(v) <= 7
                if ok and int(v) & 4:
                    ST["profile_slots"] = 0
            elif c == "arrive":
                ST.update(mode=0, sp=20.0, arrival=True, arrival_left_s=3600, valve=True, next_s=-1, heating=True)
            elif c == "return":
                ok = v > time.time()
                if ok:
                    ST.update(ret_at=int(v), ret_lead=int(float(q.get("v2", 18))), mode=3, sp=7.0)
            elif c == "return_off":
                ST.update(ret_at=0, ret_on=False)
            elif c == "boost":
                ST.update(boost=True, boost_left_s=int(v) * 60)
            elif c == "stop":
                ST.update(boost=False, arrival=False)
            elif c == "time":
                ST.update(time_valid=True, unix=int(v), _set_at=time.time())
            elif c == "sched":
                ST.update(sched_day=int(v), sched_night=int(float(q["v2"])))
            elif c == "screen":
                ST.update(scr_timeout=int(v))
            elif c == "profile":
                ST["profile"] = int(v)
            elif c == "pair":
                ST["pairing"] = True
            elif c != "save":
                ok = False
            if not ok and msg == "queued":
                msg = "bad command or value"
        self.js(dict(ok=ok, msg=msg), 200 if ok else 400)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    port = int(args[0]) if args else 8080
    if "--boot" in sys.argv:
        ST["_starting"] = 2
    print(f"TermoMade mock on http://localhost:{port}  (fake SD card: {SD})")
    ThreadingHTTPServer(("0.0.0.0", port), H).serve_forever()
