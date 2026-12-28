"""Relay against the simulated thermostat over a bad connection (no network, no real time)."""
import json
import os
import random

import pytest
from tm_relay import wire
from tm_relay.relay import Relay
from tm_relay.store import Store

from thermostat import LIB, Card, Thermostat

T0 = 1798412400            # 2026-12-28 00:00 Europe/Rome


class Link:
    """Carries messages both ways and may lose, repeat or reorder those sent with QoS 0."""
    def __init__(self, tmp, base, bad=0.0, seed=1):
        self.base, self.rng, self.bad = base, random.Random(seed), bad
        self.up = False
        self.now = float(base.now)
        self.ha, self.batches = {}, []
        self.to_base = []
        self.tmp = str(tmp)
        self.start_relay()

    def start_relay(self):
        self.store = Store(self.tmp)
        self.relay = Relay(self.store, self._pub, lambda: self.now)
        self.relay.started()

    def _pub(self, topic, p, qos, retain):
        if topic.startswith("tm/"):
            if self.up:
                self.to_base.append((topic.split("/", 2)[2], p, qos))
        elif topic.endswith("history/batch"):
            self.batches.append(json.loads(p))
        else:
            self.ha[topic.split("/", 2)[2]] = json.loads(p)

    def _air(self, msgs):
        out = []
        for m in msgs:
            if m[2] == 0 and self.rng.random() < self.bad:
                k = self.rng.random()
                if k < 0.5:
                    continue
                if k < 0.8:
                    out.append(m)
                elif out:
                    out.insert(self.rng.randrange(len(out)), m)
                    continue
            out.append(m)
        return out

    def connect(self):
        self.up = True
        self.base.connected()

    def cut(self):
        self.up = False
        self.base.out.clear()
        self.to_base.clear()
        self.relay.message("tm/termomade/online", b"0")

    def pump(self, seconds, dt=0.5):
        end = self.now + seconds
        while self.now < end:
            self.now += dt
            if self.up:
                msgs, self.to_base = self._air(self.to_base), []
                for leaf, p, _ in msgs:
                    self.base.receive(leaf, p)
                for _ in range(4):
                    self.base.step()
                msgs, self.base.out = self._air(self.base.out), []
                for leaf, p, *_ in msgs:
                    self.relay.message("tm/termomade/" + leaf, p)
            if self.now % 1 == 0:
                self.relay.tick()

    def set(self, kind, value=""):
        self.relay.message("ha/termomade/set/" + kind, str(value).encode())

    def ack_history(self):
        """Home Assistant takes every batch."""
        got = {}
        self.relay.tick()
        while self.relay.batch:
            m = self.batches[-1]
            assert m["id"] == self.relay.batch["id"]
            got.update({r[0]: r for r in m["rows"]})
            self.relay.message("ha/termomade/history/ack", json.dumps({"id": m["id"]}).encode())
            self.now += 1
            self.relay.tick()
        return got

    def same(self):
        for name, b in self.base.card.files.items():
            if wire.name_ok(name):
                p = self.store.path("%08x" % self.base.card.id, name)
                if not os.path.exists(p) or open(p, "rb").read() != bytes(b):
                    return name
        return None


def days(base, n):
    for _ in range(int(n * 1440)):
        base.minute()


def test_wire_matches_firmware():
    names = ["2026-12-28.csv", "ev-2026-12-28.csv", "nt-7.csv", "ev-nt-7.csv", "events.csv", "events-old.csv", "notime.csv", "sim-2026-12-28.csv",
             "card.id", "../x.csv", "nt-.csv", "2026-1-2.csv", ""]
    for n in names:
        assert bool(LIB.t_name_ok(n.encode())) == wire.name_ok(n), n


def test_two_offline_weeks(tmp_path):
    b = Thermostat(T0)
    days(b, 14)
    b.event("hello")
    k = Link(tmp_path, b)
    k.connect()
    k.pump(20 * 60)
    assert k.same() is None
    rows = k.ack_history()
    # every closed hour, exact billed time: 3 of 10 minutes
    assert len(rows) in (335, 336)
    last = rows[max(rows)]
    assert last[-1] == pytest.approx((max(rows) + 3600 - T0) * 0.3, abs=240)
    assert last[1] == pytest.approx(19.795, abs=0.01) and last[2] == 19.5 and last[3] == 20.09
    assert k.ha["state/meta"]["backlog_kb"] == 0
    assert k.ha["state/meta"]["history_until"] > b.now - 130


def test_fifty_random_cuts_on_a_bad_line(tmp_path):
    b = Thermostat(T0)
    days(b, 9)
    k = Link(tmp_path, b, bad=0.15, seed=4)
    rng = random.Random(9)
    for cut in range(50):
        k.connect()
        k.pump(rng.uniform(2, 45))
        k.cut()
        b.now = max(b.now, int(k.now))
        for _ in range(rng.randrange(8)):
            b.minute()
        if cut % 11 == 5:
            k.start_relay()                       # the VPS restarts
        if cut % 13 == 7:
            b.reboot(off_s=300)                   # the thermostat restarts
        k.now = max(k.now, b.now)
    k.bad = 0.0
    k.connect()
    k.pump(1800)
    assert k.same() is None
    n = k.store.db.execute("SELECT count(*), count(DISTINCT unix) FROM samples").fetchone()
    want = sum(bytes(v).count(b"\n") - 1 for n_, v in b.card.files.items() if n_.startswith("2"))
    assert n[0] == want


def test_unknown_clock_is_dated_later(tmp_path):
    b = Thermostat(T0)
    days(b, 0.2)
    b.reboot(off_s=7200, time_src=0)              # power cut, no clock for two hours
    for _ in range(120):
        b.minute()
    b.time_src = 4
    days(b, 0.2)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(300)
    assert k.same() is None
    r = k.store.db.execute("SELECT min(unix), max(unix), count(*) FROM samples WHERE name LIKE 'nt-%'").fetchone()
    start = T0 + int(0.2 * 86400) + 7200
    assert r == (start + 60, start + 7200, 120)
    assert k.store.db.execute("SELECT count(*) FROM samples WHERE unix=0").fetchone()[0] == 0


def test_approximate_clock_is_corrected(tmp_path):
    b = Thermostat(T0)
    days(b, 0.2)
    b.reboot(off_s=5 * 3600, time_src=3)          # after the cut the base starts from the SD card's time: 5 h late
    b.clock_error = -5 * 3600
    for _ in range(90):
        b.minute()
    b.time_src, b.clock_error = 4, 0
    days(b, 0.1)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(300)
    start = T0 + int(0.2 * 86400) + 5 * 3600
    r = k.store.db.execute("SELECT min(unix), count(*), min(trusted) FROM samples WHERE boot=2").fetchone()
    assert r == (start + 60, 90 + 144, 1)
    rows = k.ack_history()
    assert not [h for h in rows if T0 + 0.2 * 86400 + 3600 < h < start - 3600]   # the power cut is a gap


def test_older_file_grows_after_a_clock_correction(tmp_path):
    b = Thermostat(T0 + 20 * 3600)
    b.clock_error = 40 * 86400                    # somebody set a wrong date
    days(b, 0.05)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(60)
    b.clock_error = 0
    b.now = int(k.now)
    days(b, 0.5)
    k.now = b.now
    b.out.append(("state", b.state(), 0, True))
    k.pump(120)
    assert k.same() is None


def test_swapped_and_shortened_card(tmp_path):
    b = Thermostat(T0)
    days(b, 1)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(120)
    old = b.card
    k.cut()
    b.card = Card(0xabcdef01)
    b.now = int(k.now)
    days(b, 0.5)
    k.now = b.now
    k.connect()
    k.pump(120)
    assert k.same() is None
    k.cut()
    name = sorted(n for n in b.card.files)[0]
    del b.card.files[name][5000:]                 # the card lost the end of a file
    b.card.files[name] += b"\n"
    b.now = int(k.now)
    k.connect()
    k.pump(120)
    assert k.same() is None
    folder = os.path.dirname(k.store.path("%08x" % b.card.id, name))
    assert any(".replaced-" in f for f in os.listdir(folder))
    b.card = old
    assert k.same() is None                       # the first card's copy is untouched


def test_new_vps_copies_recent_days_first(tmp_path):
    b = Thermostat(T0 - 90 * 86400)
    for d in range(90):
        b.now = T0 - (90 - d) * 86400
        for _ in range(30):
            b.minute()
    b.now = T0
    k = Link(tmp_path, b)
    k.connect()
    order = []
    orig = k.relay._ask
    k.relay._ask = lambda n, now, tries=0: (order.append(n), orig(n, now, tries))
    k.pump(600)
    assert k.same() is None
    assert order[0] == "2026-10-29.csv" and order[-1] < "2026-10-29.csv"


def test_database_can_be_rebuilt(tmp_path):
    b = Thermostat(T0)
    days(b, 2)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(200)
    before = k.ack_history()
    k.store.db.close()
    for f in os.listdir(tmp_path):
        if f.startswith("termomade.sqlite"):
            os.remove(tmp_path / f)
    k.start_relay()
    assert k.ack_history() == before and len(before) > 40


# ------------------------------------------------------------------ requests
def online(tmp_path, **kw):
    b = Thermostat(T0, **kw)
    days(b, 0.05)
    k = Link(tmp_path, b)
    k.connect()
    k.pump(20)
    b.now = int(k.now)
    return b, k


def result(k):
    return k.ha["state/meta"]["request"]["result"]


def test_requests_reach_the_thermostat(tmp_path):
    b, k = online(tmp_path)
    k.set("sp", 21.5)
    k.pump(3)
    k.set("mode", 3)
    k.pump(3)
    k.set("arrive")
    k.pump(3)
    k.set("return", int(k.now) + 5 * 86400)
    k.pump(3)
    assert [a[0] for a in b.applied] == ["sp", "mode", "arrive", "return"]
    assert b.sp == 21.5 and result(k) == "applied"
    for kind, bad in [("sp", 30), ("sp", "x"), ("mode", 9), ("boost", 90), ("return", 5), ("return", "nan")]:
        k.set(kind, bad)
        k.pump(2)
        assert result(k) == "bad_value", (kind, bad)
    k.set("factory", 1)                           # unknown requests do not exist
    k.pump(3)
    assert len(b.applied) == 4


def test_old_request_never_heats_the_house(tmp_path):
    b, k = online(tmp_path)
    k.cut()
    k.set("arrive")
    assert result(k) == "waiting"
    k.pump(1900, dt=1)
    assert result(k) == "expired"
    k.now += 20 * 86400
    b.now = int(k.now)
    k.connect()
    k.pump(30)
    assert b.applied == []


def test_short_gap_delivers_the_newest(tmp_path):
    b, k = online(tmp_path)
    k.cut()
    for v in (18, 19, 20.5):
        k.set("sp", v)
    k.set("return", int(k.now) + 9 * 86400)
    k.pump(120, dt=1)
    k.start_relay()                               # waiting requests survive a restart of the VPS
    b.now = int(k.now)
    k.connect()
    k.pump(30)
    assert b.applied == [("sp", 20.5), ("return", b.applied[1][1])]


def test_return_waits_for_weeks(tmp_path):
    b, k = online(tmp_path)
    k.cut()
    k.set("return", int(k.now) + 30 * 86400)
    k.now += 10 * 86400
    k.relay.tick()
    b.now = int(k.now)
    k.connect()
    k.pump(20)
    assert [a[0] for a in b.applied] == ["return"]


def test_local_change_wins(tmp_path):
    b, k = online(tmp_path)
    k.cut()
    k.set("mode", 3)
    k.pump(60)
    b.now = int(k.now)
    b.local_change = int(k.now)
    k.connect()
    k.pump(20)
    assert b.applied == [] and result(k) == "local_change"


def test_lost_answer_does_not_repeat_the_action(tmp_path):
    b, k = online(tmp_path)
    k.set("arrive")
    msgs, k.to_base = k.to_base, []
    for leaf, p, _ in msgs:
        b.receive(leaf, p)                        # applied, but the line drops before the answer
    k.cut()
    k.pump(30)
    b.now = int(k.now)
    k.connect()
    k.pump(30)
    assert b.applied == [("arrive", 0.0)] and result(k) == "applied"


def test_no_clock_is_tried_again(tmp_path):
    b, k = online(tmp_path)
    b.time_src = 3
    k.set("mode", 1)
    k.pump(20)
    assert b.applied == [] and result(k) == "waiting"
    b.time_src = 4
    b.now = int(k.now)
    k.pump(20)
    assert b.applied == [("mode", 1.0)] and result(k) == "applied"


def test_relay_starts_after_the_thermostat(tmp_path):
    b = Thermostat(T0)
    days(b, 1)
    k = Link(tmp_path, b)
    for order in (("online", "state"), ("state", "online")):
        k.relay.card = ""                         # nothing known: only what the broker kept
        kept = {"online": b"1", "state": b.state()}
        k.up, k.relay.online = True, False
        for leaf in order:
            k.relay.message("tm/termomade/" + leaf, kept[leaf], retain=True)
        k.pump(3)
        assert k.relay.remote, order
    k.pump(100)
    assert k.same() is None


def test_garbage_does_not_stop_the_relay(tmp_path):
    b, k = online(tmp_path)
    rng = random.Random(3)
    for leaf in ("state", "log/list", "log/data", "ack", "online"):
        for _ in range(300):
            k.relay.message("tm/termomade/" + leaf, bytes(rng.randrange(256) for _ in range(rng.randrange(60))))
    for leaf in ("set/mode", "set/return", "history/ack", "set/../x"):
        for _ in range(100):
            k.relay.message("ha/termomade/" + leaf, bytes(rng.randrange(256) for _ in range(rng.randrange(20))))
    k.connect()
    k.set("sp", 19)
    k.pump(20)
    assert b.applied[-1] == ("sp", 19.0)
