"""Log mirror (exact copies of the SD files) and the SQLite index made from it.

The files are the truth: the database can be deleted and is built again from them."""
import datetime as dt
import logging
import os
import sqlite3
import time
from zoneinfo import ZoneInfo

from . import wire

log = logging.getLogger("store")
HOUR = 3600
# thermostat TimeSrc values whose time can be trusted (3 = SD card backup, late by the length of a power cut)
TRUSTED = (1, 2, 4)

SCHEMA = """
CREATE TABLE IF NOT EXISTS files(card TEXT, name TEXT, parsed INTEGER NOT NULL DEFAULT 0, header TEXT NOT NULL DEFAULT '',
  PRIMARY KEY(card, name));
CREATE TABLE IF NOT EXISTS samples(card TEXT, name TEXT, off INTEGER, boot INTEGER, uptime INTEGER, unix INTEGER, trusted INTEGER,
  t REAL, rh REAL, sp REAL, valve INTEGER, billed INTEGER, mode INTEGER, limp INTEGER, alarms INTEGER,
  PRIMARY KEY(card, name, off)) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS samples_unix ON samples(unix);
CREATE INDEX IF NOT EXISTS samples_boot ON samples(card, boot, trusted);
CREATE TABLE IF NOT EXISTS events(card TEXT, name TEXT, off INTEGER, unix INTEGER, uptime INTEGER, event TEXT, a REAL, b REAL,
  x REAL, y REAL, text TEXT, PRIMARY KEY(card, name, off)) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS events_unix ON events(unix);
CREATE TABLE IF NOT EXISTS boots(card TEXT, boot INTEGER, epoch INTEGER, PRIMARY KEY(card, boot)) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS hours(start INTEGER PRIMARY KEY, t REAL, t_min REAL, t_max REAL, rh REAL, rh_min REAL, rh_max REAL,
  sp REAL, billed_s INTEGER, total_s INTEGER, sent INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS kv(k TEXT PRIMARY KEY, v TEXT);
"""


def _f(s):
    return float(s) if s != "" else None


class Store:
    def __init__(self, root, tz="Europe/Rome"):
        self.root = root
        self.tz = ZoneInfo(tz)
        os.makedirs(os.path.join(root, "log"), exist_ok=True)
        self.db = sqlite3.connect(os.path.join(root, "termomade.sqlite"))
        self.db.executescript("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;" + SCHEMA)
        self.dirty = None            # oldest time whose hours must be computed again
        self._recover()

    # ---- key/value
    def get(self, k, default=None):
        r = self.db.execute("SELECT v FROM kv WHERE k=?", (k,)).fetchone()
        return r[0] if r else default

    def put(self, k, v):
        with self.db:
            self.db.execute("INSERT OR REPLACE INTO kv VALUES(?,?)", (k, str(v)))

    # ---- files
    def path(self, card, name):
        if not wire.CARD.fullmatch(card) or not wire.name_ok(name):
            raise ValueError("bad file name")
        return os.path.join(self.root, "log", card, name)

    def size(self, card, name):
        try:
            return os.path.getsize(self.path(card, name))
        except FileNotFoundError:
            return 0

    def append(self, card, name, offset, data):
        """True if the piece continues the file exactly."""
        p = self.path(card, name)
        if self.size(card, name) != offset:
            return False
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "ab") as f:
            f.write(data)
        self.parse(card, name)
        return True

    def replace(self, card, name):
        """The file on the card is shorter than the copy: keep the copy aside and start again."""
        p = self.path(card, name)
        old = "%s.replaced-%d" % (p, time.time())
        log.warning("%s/%s is shorter on the card now: old copy kept as %s", card, name, os.path.basename(old))
        os.rename(p, old)
        self._forget(card, name, 0)

    def _forget(self, card, name, from_off):
        r = self.db.execute("SELECT min(unix) FROM samples WHERE card=? AND name=? AND off>=? AND unix>0", (card, name, from_off)).fetchone()
        self._mark(r[0])
        with self.db:
            for t in ("samples", "events"):
                self.db.execute("DELETE FROM %s WHERE card=? AND name=? AND off>=?" % t, (card, name, from_off))
            self.db.execute("DELETE FROM files WHERE card=? AND name=?", (card, name))

    def _recover(self):
        """After a crash the database may know more than the disk; after a restore, less."""
        for card, name, parsed in self.db.execute("SELECT card, name, parsed FROM files").fetchall():
            if parsed > self.size(card, name):
                self._forget(card, name, 0)
        base = os.path.join(self.root, "log")
        for card in sorted(os.listdir(base)):
            if wire.CARD.fullmatch(card):
                for name in sorted(os.listdir(os.path.join(base, card))):
                    if wire.name_ok(name):
                        self.parse(card, name)

    # ---- parsing
    def parse(self, card, name):
        r = self.db.execute("SELECT parsed, header FROM files WHERE card=? AND name=?", (card, name)).fetchone()
        pos, header = r if r else (0, "")
        with open(self.path(card, name), "rb") as f:
            f.seek(pos)
            raw = f.read()
        end = raw.rfind(b"\n") + 1            # an unfinished last line waits for its rest
        if not end:
            return
        is_ev = name.startswith("ev")
        samples, events, bad = [], [], 0
        off = pos
        for line in raw[:end].split(b"\n")[:-1]:
            here, off = off, off + len(line) + 1
            s = line.replace(b"\0", b"").decode("utf-8", "replace").strip()
            if not s:
                continue
            if s.startswith("unix,"):
                header = s
            elif s.startswith("#anchor,"):
                self._anchor(card, s)
            else:
                try:
                    if is_ev:
                        events.append(self._event(card, name, here, s))
                    else:
                        samples.append(self._sample(card, name, here, s, header))
                except (ValueError, KeyError, IndexError):
                    bad += 1
        if bad:
            log.warning("%s/%s: %d damaged line(s) skipped", card, name, bad)
        with self.db:
            self.db.executemany("INSERT OR REPLACE INTO samples VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", samples)
            self.db.executemany("INSERT OR REPLACE INTO events VALUES(?,?,?,?,?,?,?,?,?,?,?)", events)
            self.db.execute("INSERT OR REPLACE INTO files VALUES(?,?,?,?)", (card, name, pos + end, header))
        for s in samples:
            if s[6] and s[3]:
                self._epoch(card, s[3], s[5] - s[4])
        self._date(card, {s[3] for s in samples if not s[6] and s[3]})
        self._mark(min((s[5] for s in samples if s[5]), default=None))

    def _sample(self, card, name, off, s, header):
        cols, f = header.split(","), s.split(",")
        if len(f) != len(cols):
            raise ValueError("field count")
        d = dict(zip(cols, f))
        unix, up = int(d["unix"]), int(d["uptime_s"])
        boot = int(d.get("boot") or 0)
        src = int(d.get("time_src") or 0)
        # firmware before 0.11 does not say where its time came from: take it as it is
        trusted = 1 if unix and (src in TRUSTED or "time_src" not in d) else 0
        t = _f(d["t_ctrl"])
        if t is not None and not -50 <= t <= 100:
            raise ValueError("temperature")
        heating = int(d["mode"]) != 4
        return (card, name, off, boot, up, unix, trusted, t, _f(d["rh"]), _f(d["sp"]) if heating else None, int(d["valve"]),
                int(d["billed_today_s"]), int(d["mode"]), int(d["limp"]), int(d["alarms"]))

    @staticmethod
    def _event(card, name, off, s):
        f = s.split(",", 8)
        return (card, name, off, int(f[0]), int(f[2]), f[3], float(f[4]), float(f[5]), float(f[6]), float(f[7]), f[8] if len(f) > 8 else "")

    # ---- times of lines written without a trusted clock
    def _anchor(self, card, s):
        try:
            _, boot, unix, up = s.split(",")
            self._epoch(card, int(boot), int(unix) - int(up))
        except ValueError:
            pass

    def _epoch(self, card, boot, epoch):
        if self.db.execute("SELECT 1 FROM boots WHERE card=? AND boot=?", (card, boot)).fetchone():
            return
        with self.db:
            self.db.execute("INSERT INTO boots VALUES(?,?,?)", (card, boot, epoch))
        self._date(card, {boot})

    def _date(self, card, boots):
        for boot in boots:
            r = self.db.execute("SELECT epoch FROM boots WHERE card=? AND boot=?", (card, boot)).fetchone()
            if not r:
                continue
            q = "FROM samples WHERE card=? AND boot=? AND trusted=0"
            old = self.db.execute("SELECT min(CASE WHEN unix>0 THEN unix END), min(uptime) " + q, (card, boot)).fetchone()
            if old[1] is None:
                continue
            with self.db:
                self.db.execute("UPDATE samples SET unix=uptime+?, trusted=1 WHERE card=? AND boot=? AND trusted=0", (r[0], card, boot))
            self._mark(old[0])
            self._mark(old[1] + r[0])

    # ---- hours
    def _mark(self, unix):
        if unix and (self.dirty is None or unix < self.dirty):
            self.dirty = unix

    def update_hours(self):
        """Compute the closed hours from the oldest changed one on. Hours that change are sent again."""
        if self.dirty is None:
            return
        start = self.dirty - self.dirty % HOUR
        self.dirty = None
        # an hour is closed when a later sample exists; unknown times (unix 0) stay out
        last = self.db.execute("SELECT max(unix) FROM samples").fetchone()[0] or 0
        end = last - last % HOUR
        prev = self.db.execute("SELECT unix, billed FROM samples WHERE unix>0 AND unix<? ORDER BY unix DESC LIMIT 1", (start,)).fetchone()
        r = self.db.execute("SELECT total_s FROM hours WHERE start<? ORDER BY start DESC LIMIT 1", (start,)).fetchone()
        total = r[0] if r else 0
        known = {r[0]: r[1:] for r in self.db.execute(
            "SELECT start,t,t_min,t_max,rh,rh_min,rh_max,sp,billed_s,total_s FROM hours WHERE start>=?", (start,))}
        hours = {}
        for unix, t, rh, sp, billed in self.db.execute(
                "SELECT unix, t, rh, sp, billed FROM samples WHERE unix>=? AND unix<? ORDER BY unix", (max(start, 1), end)):
            h = hours.setdefault(unix - unix % HOUR, ([], [], [], [0]))
            for lst, v in zip(h, (t, rh, sp)):
                if v is not None:
                    lst.append(v)
            if prev:
                # the counter restarts at midnight and may go back a little at a reboot; it can never
                # grow faster than time
                gain = billed - prev[1] if billed >= prev[1] else billed
                h[3][0] += max(0, min(gain, unix - prev[0]))
            prev = (unix, billed)

        def stats(v):
            return (round(sum(v) / len(v), 3), min(v), max(v)) if v else (None, None, None)
        rows = []
        for s in sorted(hours):
            t, rh, sp, b = hours[s]
            total += b[0]
            row = stats(t) + stats(rh) + (stats(sp)[0], b[0], total)
            if known.pop(s, None) != row:
                rows.append((s,) + row + (0,))
        with self.db:
            self.db.executemany("INSERT OR REPLACE INTO hours VALUES(?,?,?,?,?,?,?,?,?,?,?)", rows)
            self.db.executemany("DELETE FROM hours WHERE start=?", [(s,) for s in known])

    def unsent_hours(self, limit=48):
        return self.db.execute("SELECT start,t,t_min,t_max,rh,rh_min,rh_max,sp,total_s FROM hours WHERE sent=0 ORDER BY start LIMIT ?",
                               (limit,)).fetchall()

    def mark_sent(self, rows):
        """Only rows that did not change since they were sent."""
        with self.db:
            self.db.executemany("UPDATE hours SET sent=1 WHERE start=? AND t IS ? AND t_min IS ? AND t_max IS ? AND rh IS ? AND "
                                "rh_min IS ? AND rh_max IS ? AND sp IS ? AND total_s=?", rows)

    def resend_all(self):
        with self.db:
            self.db.execute("UPDATE hours SET sent=0")

    def last_sample(self):
        return self.db.execute("SELECT max(unix) FROM samples").fetchone()[0] or 0

    def local_date(self, unix):
        return dt.datetime.fromtimestamp(unix, self.tz).date()
