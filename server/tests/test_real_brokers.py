"""End to end with two real Mosquitto brokers (VPS and home, bridged over TLS), the real relay process, and a
thermostat client. Files come from tmctl.py, so this also tests the setup. Needs mosquitto + openssl."""
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import time

import paho.mqtt.client as mqtt
import pytest
from tm_relay.__main__ import make_client

from thermostat import Thermostat

HERE = os.path.dirname(os.path.abspath(__file__))
MOSQUITTO = os.environ.get("MOSQUITTO", "mosquitto")
CTL = os.path.join(HERE, "..", "tmctl.py")
pytestmark = pytest.mark.skipif(not shutil.which(MOSQUITTO), reason="mosquitto not installed")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def ctl(d, cmd, ok=True):
    r = subprocess.run([sys.executable, CTL, cmd, "--site", d / "site.toml", "--secrets", d / "secrets", "--out", d / "out"], capture_output=True, text=True)
    assert (r.returncode == 0) == ok, r.stdout + r.stderr
    return r.stdout + r.stderr


def until(f, s=20):
    end = time.time() + s
    while time.time() < end:
        if f():
            return True
        time.sleep(0.05)
    return False


class World:
    """VPS and home on this computer: the generated files with only paths and inner ports changed."""
    def __init__(self, d, address="localhost", domain=""):
        self.d, self.port, self.inner, self.home_port, self.procs = d, free_port(), free_port(), free_port(), []
        self.configure(address, domain)

    def configure(self, address, domain=""):
        (self.d / "site.toml").write_text('address = "%s"\ndomain = "%s"\nport = %d\n' % (address, domain, self.port))
        ctl(self.d, "render")

    def start(self):
        o = self.d / "out"
        user = "user root\n" if os.geteuid() == 0 else ""
        t = (o / "mosquitto/termomade.conf").read_text().replace("/etc/mosquitto/termomade", str(o / "mosquitto"))
        (self.d / "vps.conf").write_text(user + t.replace("listener 1883 ", "listener %d " % self.inner))
        t = (o / "homeassistant/termomade.conf").read_text().replace("/ssl/", str(o / "homeassistant") + "/").replace("restart_timeout 10 300", "restart_timeout 1")
        (self.d / "home.conf").write_text(user + "allow_anonymous true\nlistener %d 127.0.0.1\n" % self.home_port + t)
        t = (o / "relay.toml").read_text().replace("port = 1883", "port = %d" % self.inner).replace("/var/lib/tm-relay", str(self.d / "data"))
        (self.d / "relay.toml").write_text(t)
        self.run(MOSQUITTO, "-c", self.d / "vps.conf")
        time.sleep(0.4)
        self.run(sys.executable, "-m", "tm_relay", self.d / "relay.toml", cwd=os.path.join(HERE, ".."))
        self.run(MOSQUITTO, "-c", self.d / "home.conf")

    def run(self, *cmd, cwd=None):
        self.procs.append(subprocess.Popen([str(c) for c in cmd], cwd=cwd, stdout=open(self.d / "log.txt", "a"), stderr=subprocess.STDOUT))

    def stop(self):
        for p in reversed(self.procs):
            p.terminate()
        for p in self.procs:
            p.wait(10)
        self.procs = []


@pytest.fixture
def world(tmp_path):
    w = World(tmp_path)
    w.start()
    yield w
    w.stop()


def thermostat_client(w, base, host="localhost"):
    """What the CYD does with thermostat.txt."""
    cfg = dict(ln.split(" = ", 1) for ln in (w.d / "out/thermostat.txt").read_text().splitlines() if " = " in ln)
    c = make_client(cfg["device"])
    c.username_pw_set(cfg["user"], cfg["pass"])
    c.tls_set(ca_certs=str(w.d / "secrets/ca.crt"), tls_version=ssl.PROTOCOL_TLSv1_2)
    pre = "tm/%s/" % cfg["device"]
    c.will_set(pre + "online", "0", 1, True)
    c.on_message = lambda _c, _u, m: base.receive(m.topic[len(pre):], m.payload)

    def on_connect(*a):
        c.subscribe([(pre + "log/want", 0), (pre + "cmd", 1)])
        base.connected()
    c.on_connect = on_connect
    c.connect(host, w.port, 30)

    def work(seconds, done=lambda: False):
        end = time.time() + seconds
        while time.time() < end and not done():
            c.loop(0.005)
            base.now = int(time.time())
            base.step()
            out, base.out = base.out, []
            for leaf, p, q, r in out:
                c.publish(pre + leaf, p, q, r)
        return done()
    return c, work


def test_whole_chain(world):
    base = Thermostat(int(time.time()) - 2 * 86400)
    for _ in range(2 * 1440):
        base.minute()
    ha = {}
    h = make_client("ha")

    def on_ha(c, u, m):
        leaf = m.topic.split("/", 2)[2]
        ha[leaf] = m.payload
        if leaf == "history/batch":
            d = json.loads(m.payload)
            ha.setdefault("rows", {}).update({r[0]: r for r in d["rows"]})
            c.publish("termomade/termomade/history/ack", json.dumps({"id": d["id"]}), 1)
    h.on_message = on_ha
    h.connect("127.0.0.1", world.home_port)
    h.subscribe("termomade/termomade/#", 1)
    h.loop_start()
    c, work = thermostat_client(world, base)
    copy = world.d / "data/log/00c0ffee"

    def copied():
        return all((copy / n).exists() and (copy / n).read_bytes() == bytes(b) for n, b in base.card.files.items())
    assert work(40, copied), (world.d / "log.txt").read_text()[-3000:]
    assert work(20, lambda: len(ha.get("rows", {})) >= 46), (world.d / "log.txt").read_text()[-3000:]
    assert ha["bridge"] == b"1" and ha["state/online"] == b"1"
    # a request from home reaches the thermostat and its answer comes back
    h.publish("termomade/termomade/set/sp", "19.5", 0)
    assert work(10, lambda: base.sp == 19.5)
    assert work(10, lambda: (json.loads(ha["state/meta"])["request"] or {}).get("result") == "applied")
    # the line drops without a goodbye: the last will tells Home Assistant
    c._sock_close() if hasattr(c, "_sock_close") else c.socket().close()
    assert until(lambda: ha["state/online"] == b"0")
    h.loop_stop()


def test_access_rules(world):
    pw = json.loads((world.d / "secrets/passwords.json").read_text())

    def client(user, password):
        got, rc = [], []
        c = make_client("t-" + user)
        c.username_pw_set(user, password)
        c.tls_set(ca_certs=str(world.d / "secrets/ca.crt"))
        c.on_connect = lambda *a: rc.append(a[3])
        c.on_message = lambda _c, _u, m: got.append(m.topic)
        c.connect("localhost", world.port)
        c.loop_start()
        assert until(lambda: rc)
        return c, got, rc[0]
    assert client("base", "wrong")[2] != 0
    assert client("nobody", "")[2] != 0
    spy, seen, _ = client("relay", pw["relay"])
    spy.subscribe("#")
    base, base_got, rc = client("base", pw["base"])
    home, home_got, rc2 = client("home", pw["home"])
    assert rc == rc2 == 0
    base.subscribe("#")
    home.subscribe("#")
    time.sleep(0.5)
    seen.clear()
    for t in ("tm/termomade/cmd", "ha/termomade/state/live", "ha/termomade/set/mode", "tm/other/state", "tm/termomade/state"):
        base.publish(t, "x", 1)
    for t in ("tm/termomade/cmd", "tm/termomade/state", "ha/termomade/state/live", "ha/termomade/set/none"):
        home.publish(t, "x", 1)
    time.sleep(1.0)
    assert sorted(seen) == ["ha/termomade/set/none", "tm/termomade/state"]
    assert not [t for t in base_got if t.startswith("ha/")] and not [t for t in home_got if t.startswith("tm/")]
    for x in (spy, base, home):
        x.loop_stop()


def test_new_domain_keeps_keys(tmp_path):
    """First an address, later a domain: same authority and passwords, new certificate, old address still valid."""
    w = World(tmp_path, address="127.0.0.1")
    keep = [(w.d / "secrets" / f).read_bytes() for f in ("ca.key", "ca.crt", "passwords.json", "server.key")]
    first = (w.d / "secrets/server.crt").read_bytes()
    assert "host = 127.0.0.1\n" in (w.d / "out/thermostat.txt").read_text()
    ctl(w.d, "render")
    assert (w.d / "secrets/server.crt").read_bytes() == first          # nothing changed: same certificate
    w.configure("127.0.0.1", domain="localhost")
    assert keep == [(w.d / "secrets" / f).read_bytes() for f in ("ca.key", "ca.crt", "passwords.json", "server.key")]
    assert "host = localhost\n" in (w.d / "out/thermostat.txt").read_text()
    assert "address localhost:" in (w.d / "out/homeassistant/termomade.conf").read_text()
    w.start()
    try:
        assert "OK" in ctl(w.d, "check")
        for host in ("localhost", "127.0.0.1"):
            c, work = thermostat_client(w, Thermostat(int(time.time())), host)
            assert work(5, lambda: c.is_connected())
            c.disconnect()
        w.configure("127.0.0.1", domain="other.example.org")           # wrong name for this server
        assert "127.0.0.1" in (w.d / "secrets/server.names").read_text()
    finally:
        w.stop()


@pytest.mark.parametrize("text,msg", [("", "set domain or address"), ('domain = "https://x.org"', "not a name"), ('address="a b"', "not a name"),
                                      ('address="x.org"\nport=1883', "port must"), ('address="x.org"\ndevice="A/B"', "device"), ('adress="x"', "unknown setting")])
def test_clear_errors(tmp_path, text, msg):
    (tmp_path / "site.toml").write_text(text)
    assert msg in ctl(tmp_path, "render", ok=False)


def test_firmware_accepts_the_generated_text(tmp_path):
    import ctypes as ct
    from thermostat import LIB
    w = World(tmp_path, address="203.0.113.7", domain="casa.example.org")
    text = (w.d / "out/thermostat.txt").read_bytes()
    host, user, pw, ca, err = (ct.create_string_buffer(n) for n in (70, 40, 70, 2100, 50))
    port = LIB.t_config(text, host, user, pw, ca, err, ct.c_size_t(50))
    assert port == w.port, err.value
    assert host.value == b"casa.example.org" and user.value == b"base"
    assert ca.value.strip() == (w.d / "secrets/ca.crt").read_bytes().strip() and len(ca.value) < 1200
