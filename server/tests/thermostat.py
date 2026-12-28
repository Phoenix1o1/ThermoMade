"""A simulated thermostat for the tests: SD card, clock and connection are faked, the wire formats and the
request checks are the firmware's own C++ (firmware/lib/tm_sync, built into a shared library)."""
import ctypes as ct
import datetime as dt
import json
import os
import subprocess
import tempfile
from zoneinfo import ZoneInfo

HERE = os.path.dirname(os.path.abspath(__file__))
SYNC = os.path.join(HERE, "..", "..", "firmware", "lib", "tm_sync", "src")
TZ = ZoneInfo("Europe/Rome")
HEADER = ("unix,local,uptime_s,t_ctrl,src,t_room,rh,t_base,t_base_corr,offset,sp,mode,period,boost,u,p,i,valve,reason,"
          "billed_today_s,pulses_today,alarms,limp,humidity,dew_c,rssi,node_age_s,arrival,light_pct,"
          "held,window,limp_profile,chip_c,cpu_mhz,node_bat_mv,node_bat_pct,node_sensor_err,node_err,node_err_total,boot,time_src\n")
EVHEAD = "unix,local,uptime_s,event,a,b,x,y\n"
TYPES = ["mode", "sp", "arrive", "boost", "stop", "window", "return", "return_cancel"]


def build():
    so = os.path.join(tempfile.mkdtemp(prefix="tm_wire_"), "tm_wire.so")
    subprocess.run(["g++", "-std=c++17", "-O1", "-shared", "-fPIC", "-I", SYNC, os.path.join(HERE, "tm_wire.cpp"),
                    os.path.join(SYNC, "tm_sync.cpp"), "-o", so], check=True)
    lib = ct.CDLL(so)
    lib.t_piece.restype = ct.c_size_t
    lib.t_piece.argtypes = [ct.c_char_p, ct.c_size_t, ct.c_uint32, ct.c_char_p, ct.c_uint32, ct.c_char_p, ct.c_size_t]
    lib.t_gate.restype = ct.c_void_p
    lib.t_cmd.restype = ct.c_char_p
    lib.t_cmd.argtypes = [ct.c_void_p, ct.c_char_p, ct.c_size_t, ct.c_uint32, ct.c_int, ct.c_uint32, ct.POINTER(ct.c_uint64),
                          ct.POINTER(ct.c_int), ct.POINTER(ct.c_double)]
    return lib


LIB = build()


class Card:
    def __init__(self, cid):
        self.id, self.files, self.cur = cid, {}, {}

    def append(self, name, header, line):
        b = self.files.setdefault(name, bytearray())
        if not b and header:
            b += header.encode()
        b += line.encode()
        self.cur["ev" if name.startswith("ev") else "min"] = name


class Thermostat:
    def __init__(self, now, card=None, boot=1, time_src=4):
        self.now, self.card = now, card or Card(0x00c0ffee)
        self.boot, self.up, self.time_src = boot, 0, time_src       # time_src 0 = no clock
        self.clock_error = 0
        self.billed, self.day = 0, None
        self.t, self.sp, self.mode, self.valve = 19.5, 20.0, 0, 0
        self.gate, self.local_change, self.applied = LIB.t_gate(), 0, []
        self.nt_open = False
        self.out = []                                               # (leaf, payload, qos, retain)
        self.want, self.left = None, 0

    # ---- a minute of life
    def shown(self):
        return 0 if self.time_src == 0 else self.now + self.clock_error

    def minute(self):
        self.now += 60
        self.up += 60
        u = self.shown()
        loc = dt.datetime.fromtimestamp(u, TZ).strftime("%Y-%m-%d %H:%M:%S") if u else ""
        if u and loc[:10] != self.day:
            if self.day:
                self.billed = 0
            self.day = loc[:10]
        self.valve = 1 if (self.now // 60) % 10 < 3 else 0
        self.billed += 60 * self.valve
        self.t = 19.5 + (self.now // 60 % 60) / 100
        line = "%d,%s,%d,%.2f,2,%.2f,45.0,,,0.000,%.2f,%d,0,0,0.3000,0.1000,0.2000,%d,1,%d,3,0,0,1,7.0,-60,5,0,40,0,0,0,48.0,80,,,0,0,0,%d,%d\n" % (
            u, loc, self.up, self.t, self.t, self.sp, self.mode, self.valve, self.billed, self.boot, self.time_src)
        if u:
            if self.nt_open and self.time_src != 3:
                self.card.append("nt-%d.csv" % self.boot, None, "#anchor,%d,%d,%d\n" % (self.boot, u, self.up))
                self.nt_open = False
            self.card.append(loc[:10] + ".csv", HEADER, line)
        else:
            self.nt_open = True
            self.card.append("nt-%d.csv" % self.boot, HEADER, line)

    def event(self, text):
        u = self.shown()
        loc = dt.datetime.fromtimestamp(u, TZ).strftime("%Y-%m-%d %H:%M:%S") if u else ""
        name = "ev-%s.csv" % loc[:10] if u else "ev-nt-%d.csv" % self.boot
        self.card.append(name, EVHEAD, "%d,%s,%d,text,0,0,0,0,%s\n" % (u, loc, self.up, text))

    def reboot(self, off_s=0, time_src=None):
        self.now += off_s
        self.boot, self.up = self.boot + 1, 0
        self.nt_open = False
        if time_src is not None:
            self.time_src = time_src
        self.want, self.left = None, 0

    # ---- connection
    def state(self):
        return json.dumps(dict(v=1, ts=self.shown(), t=round(self.t, 2), sp=self.sp, mode=self.mode, valve=self.valve, card="%08x" % self.card.id,
                               files={n: len(self.card.files[n]) for n in self.card.cur.values()})).encode()

    def connected(self):
        self.want, self.left = None, 0
        self.out += [("online", b"1", 1, True), ("state", self.state(), 0, True)]

    def receive(self, leaf, p):
        if leaf == "log/want":
            card, off, cnt, name = ct.c_uint32(), ct.c_uint32(), ct.c_uint8(), ct.create_string_buffer(40)
            k = LIB.t_want(p, ct.c_size_t(len(p)), ct.byref(card), name, ct.byref(off), ct.byref(cnt))
            if k == 1:
                names = [n for n in self.card.files if LIB.t_name_ok(n.encode())]
                pages = [names[i:i + 25] for i in range(0, len(names), 25)] or [[]]
                for i, pg in enumerate(pages):
                    body = "%08x;%d;%d\n" % (self.card.id, i, i == len(pages) - 1) + "".join("%s;%d\n" % (n, len(self.card.files[n])) for n in pg)
                    self.out.append(("log/list", body.encode(), 0, False))
            elif k == 2 and card.value == self.card.id:
                self.want, self.left = [name.value.decode(), off.value], cnt.value
        elif leaf == "cmd":
            seq, typ, val = ct.c_uint64(), ct.c_int(), ct.c_double()
            v = LIB.t_cmd(self.gate, p, len(p), self.shown(), self.time_src in (1, 2, 4), self.local_change, ct.byref(seq), ct.byref(typ), ct.byref(val))
            if typ.value >= 0:
                kind = TYPES[typ.value]
                self.applied.append((kind, val.value))
                if kind == "mode":
                    self.mode = int(val.value)
                if kind == "sp":
                    self.sp = val.value
            self.out.append(("ack", b"%d;%s" % (seq.value, v), 1, False))

    def step(self):
        """Sends one piece, like the network task."""
        if not self.left:
            return
        name, off = self.want
        data = bytes(self.card.files.get(name, b"")[off:off + 1024])
        if not data:
            self.left = 0
            return
        buf = ct.create_string_buffer(1100)
        n = LIB.t_piece(buf, 1100, self.card.id, name.encode(), off, data, len(data))
        self.out.append(("log/data", buf.raw[:n], 0, False))
        self.want[1] += len(data)
        self.left = self.left - 1 if len(data) == 1024 else 0
