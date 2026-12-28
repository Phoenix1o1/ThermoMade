"""The rules of the relay. No network code: `publish` and `clock` are given, so tests drive it directly.

Topics   tm/<device>/...  thermostat    ha/<device>/...  Home Assistant (through its broker's bridge)"""
import json
import logging
import re

from . import wire

log = logging.getLogger("relay")

LIFE_S = 1800               # immediate requests
KINDS = {"mode": (0, 4), "sp": (5, 25), "arrive": None, "boost": (1, 60), "stop": None, "window": None, "return": None, "return_cancel": None}
RETRY = ("busy", "no_clock")
WINDOW = 4                  # pieces asked at a time
WAIT_S = 12                 # no answer: ask again
RELIST_S = 6 * 3600


class Relay:
    def __init__(self, store, publish, clock, device="termomade", first_days=60):
        self.store, self.publish, self.clock = store, publish, clock
        self.tm, self.ha = "tm/%s/" % device, "ha/%s/" % device
        self.first_days = first_days
        self.online = False
        self.last_seen = int(float(store.get("last_seen", 0)))
        self.card = store.get("card", "")
        self.remote = {}            # file sizes on the card
        self.listing = None         # {"files", "page", "have", "at"} while the list arrives
        self.list_at = 0
        self.want = None            # {"name", "offset", "end", "at", "tries"}
        self.pause_until = 0
        self.pending = json.loads(store.get("pending", "[]"))
        self.result = json.loads(store.get("result", "null"))
        self.batch = None           # history rows on their way to HA
        self.batch_id = 0
        self.meta = None

    def topics(self):
        return [(self.tm + "online", 1), (self.tm + "state", 0), (self.tm + "log/list", 0), (self.tm + "log/data", 0), (self.tm + "ack", 1),
                (self.ha + "set/+", 0), (self.ha + "history/ack", 1)]

    def started(self):
        self._send_online()
        self._send_meta()

    # ------------------------------------------------------------ incoming
    def message(self, topic, payload, retain=False):
        try:
            if topic.startswith(self.tm):
                self._from_base(topic[len(self.tm):], payload, retain)
            elif topic.startswith(self.ha):
                self._from_ha(topic[len(self.ha):], payload, retain)
        except Exception:                      # one bad message must not stop the relay
            log.exception("message on %s", topic)

    def _from_base(self, leaf, p, retain):
        now = self.clock()
        if leaf == "online":
            on, was = p == b"1", self.online
            self.online = on
            if on and not was:
                log.info("thermostat online")
                self._start_list(now)
            if was and not on:
                log.info("thermostat offline")
                self.want = self.listing = None
            self._send_online()
            self._send_meta()
            return
        if leaf == "state":
            if not retain:
                self.last_seen = int(now)
            self._state(p, now, retain)
            return
        if retain:
            return
        self.last_seen = int(now)
        if leaf == "log/list":
            self._list(p, now)
        elif leaf == "log/data":
            self._data(p, now)
        elif leaf == "ack":
            self._ack(p, now)

    def _state(self, p, now, retain=False):
        """retain: the last state, kept by the broker (the relay started after the thermostat connected)."""
        d = json.loads(p)
        if not isinstance(d, dict):
            return
        card = d.get("card", "")
        if card != self.card and wire.CARD.fullmatch(card) and card != "00000000":
            log.info("SD card %s", card)
            self.card = card
            self.store.put("card", card)
            self.remote, self.want, self.listing = {}, None, None
            self._start_list(now)
        if card == self.card and not retain:
            for name, size in d.get("files", {}).items():
                if wire.name_ok(name) and isinstance(size, int):
                    self.remote[name] = max(size, self.remote.get(name, 0))
        self.publish(self.ha + "state/live", p, 1, True)

    # ------------------------------------------------------------ log copy
    def _start_list(self, now):
        if not self.card or not self.online:
            return                             # the first state names the card
        self.remote = {}                       # from here on: sizes seen after the list was asked
        self.listing = {"files": {}, "page": 0, "at": now}
        self.list_at = now
        self.publish(self.tm + "log/want", wire.want_list(), 0, False)

    def _list(self, p, now):
        r = wire.parse_list(p)
        if not r or not self.listing or r[0] != self.card:
            return
        _, page, last, files = r
        if page != self.listing["page"]:
            self.listing = None                # a page got lost: ask again later
            self.list_at = now - RELIST_S + 60
            return
        for name, size in files.items():
            self.listing["files"][name] = size
            # shorter than the copy, also in the states since then: the card lost data (or was changed)
            have = self.store.size(self.card, name)
            if max(size, self.remote.get(name, 0)) < have:
                self.store.replace(self.card, name)
        self.listing["page"] += 1
        self.listing["at"] = now
        if last:
            for name, size in self.listing["files"].items():
                self.remote[name] = max(size, self.remote.get(name, 0))
            self.listing = None

    def missing(self):
        """(name, bytes missing) in the order to fetch: undated files, the last weeks, then the older ones."""
        today = self.store.local_date(self.clock())
        out = []
        for name, size in self.remote.items():
            gap = size - self.store.size(self.card, name)
            if gap <= 0:
                continue
            m = re.search(r"\d{4}-\d{2}-\d{2}", name)
            old = False
            if m:
                try:
                    old = (today - today.fromisoformat(m.group())).days > self.first_days
                except ValueError:
                    pass
            out.append(((2 if old else 1 if m else 0, m.group() if m else "", name), name, gap))
        return [(n, g) for _, n, g in sorted(out)]

    def _ask(self, name, now, tries=0):
        have = self.store.size(self.card, name)
        count = min(WINDOW, max(1, -(-(self.remote[name] - have) // wire.PIECE)))
        self.want = {"name": name, "next": have, "left": count, "at": now, "tries": tries}
        self.publish(self.tm + "log/want", wire.want_file(self.card, name, have, count), 0, False)

    def _data(self, p, now):
        r = wire.parse_piece(p)
        if not r or r[0] != self.card:
            return
        _, name, off, data = r
        if not self.store.append(self.card, name, off, data):
            return                             # repeated or out of order: the time-out asks again
        w = self.want
        if w and w["name"] == name:
            w.update(at=now, left=w["left"] - 1, tries=0)
            if w["left"] <= 0 or len(data) < wire.PIECE:
                self.want = None
                self._next(now)

    def _next(self, now):
        if not self.online or self.want or self.listing or now < self.pause_until:
            return
        m = self.missing()
        if m:
            self._ask(m[0][0], now)

    # ------------------------------------------------------------ requests
    def _from_ha(self, leaf, p, retain):
        now = self.clock()
        if leaf == "history/ack":
            d = json.loads(p)
            if d.get("resend"):
                self.batch = None
                self.store.resend_all()
            elif self.batch and d.get("id") == self.batch["id"]:
                self.store.mark_sent(self.batch["rows"])
                self.batch = None
            return
        if not leaf.startswith("set/") or retain:
            return
        kind = leaf[4:]
        if kind not in KINDS:
            return
        value = None
        try:
            if KINDS[kind]:
                value = float(p)
                lo, hi = KINDS[kind]
                if not lo <= value <= hi:
                    raise ValueError
            elif kind == "return":
                value = int(float(p))
                if not now < value <= now + 120 * 86400:
                    raise ValueError
        except ValueError:
            return self._finish(dict(kind=kind, value=None), "bad_value", now)
        seq = max(int(now * 1000), int(self.store.get("seq", 0)) + 1)
        self.store.put("seq", seq)
        c = dict(seq=seq, issued=int(now), expires=value if kind == "return" else int(now) + LIFE_S, kind=kind, value=value, at=0)
        # a newer request replaces a waiting one it makes pointless
        same = {"return": ("return", "return_cancel"), "return_cancel": ("return", "return_cancel"),
                "mode": ("mode", "sp", "arrive", "boost", "stop"), "arrive": ("mode", "sp", "arrive", "boost", "stop")}.get(kind, (kind,))
        self.pending = [q for q in self.pending if q["kind"] not in same] + [c]
        self.result = dict(kind=kind, value=value, result="waiting", at=int(now))
        self._save()
        self._deliver(now)
        self._send_meta()

    def _deliver(self, now):
        if any(q["expires"] <= now for q in self.pending):
            for q in [q for q in self.pending if q["expires"] <= now]:
                self.pending.remove(q)
                self._finish(q, "expired", now)
        if self.online and self.pending and now - self.pending[0]["at"] >= 10:
            q = self.pending[0]                # one at a time, oldest first: numbers arrive in order
            q["at"] = now
            self.publish(self.tm + "cmd", wire.command(q["seq"], q["issued"], q["expires"], q["kind"], q["value"]), 1, False)

    def _ack(self, p, now):
        a = wire.parse_ack(p)
        if not a or not self.pending or a[0] != self.pending[0]["seq"]:
            return
        if a[1] in RETRY:
            return                             # tried again until it expires
        self._finish(self.pending.pop(0), a[1], now)
        self._deliver(now)

    def _finish(self, q, result, now):
        log.info("request %s %s: %s", q["kind"], q["value"], result)
        self.result = dict(kind=q["kind"], value=q["value"], result=result, at=int(now))
        self._save()
        self._send_meta()

    def _save(self):
        self.store.put("pending", json.dumps(self.pending))
        self.store.put("result", json.dumps(self.result))

    # ------------------------------------------------------------ outgoing
    def _send_online(self):
        self.publish(self.ha + "state/online", b"1" if self.online else b"0", 1, True)

    def _send_meta(self):
        backlog = sum(g for _, g in self.missing()) if self.card else 0
        m = dict(last_seen=self.last_seen // 60 * 60, history_until=self.store.last_sample() // 60 * 60,
                 backlog_kb=(backlog + 1023) // 1024, request=self.result)
        if m != self.meta:
            self.meta = m
            self.publish(self.ha + "state/meta", json.dumps(m).encode(), 1, True)

    def tick(self):
        """About once a second."""
        now = self.clock()
        if self.online:
            if self.listing and now - self.listing["at"] > WAIT_S * 2:
                self.listing = None
                self.list_at = now - RELIST_S + 60
            if self.card and not self.listing and now - self.list_at >= RELIST_S:
                self._start_list(now)
            if self.want and now - self.want["at"] > WAIT_S:
                if self.want["tries"] >= 4:
                    log.warning("no answer for %s: pause, then a new list", self.want["name"])
                    self.want = None
                    self.pause_until = now + 60
                    self.list_at = 0
                else:
                    self._ask(self.want["name"], now, self.want["tries"] + 1)
            self._next(now)
        self._deliver(now)
        # history for HA: not while the copy is running (hours would be sent many times)
        busy = self.online and (self.want or self.listing)
        if not busy or now - float(self.store.get("hours_at", 0)) > 120:
            if self.store.dirty is not None:
                self.store.put("hours_at", now)
                self.store.update_hours()
        if self.batch is None or now - self.batch["at"] > 60:
            rows = self.store.unsent_hours()
            self.batch = None
            if rows:
                self.batch_id = max(self.batch_id + 1, int(now * 1000))
                self.batch = dict(id=self.batch_id, rows=rows, at=now)
                self.publish(self.ha + "history/batch", json.dumps(dict(v=1, id=self.batch_id, rows=rows)).encode(), 1, False)
        if int(now) % 10 == 0 or self.meta is None:
            self._send_meta()
            self.store.put("last_seen", self.last_seen)
