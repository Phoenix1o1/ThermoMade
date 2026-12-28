# 17 — Remote access: the house → private VPS → Home Assistant

Status (2026-12-28): **built and tested on a PC, never run on the thermostat.** Base fw 0.11 with the
network off by default, [server/](../server/README.md) (VPS) and [ha/](../ha/README.md) (Home Assistant). The VPS and
the domain are settings (§7). What is left: §8 and the first run in §11. Numbers 15 and 16 are left free
for the firmware review and the bench run 2 checklist, which are written but not merged yet.
This repository is public: no addresses, host names, users or keys belong in this file.

## 1. What it must do

| ID | Requirement |
|---|---|
| R1 | The thermostat reports to a private VPS whenever the house has internet, and Home Assistant (HA) at the other home shows it |
| R2 | Everything logged while offline arrives later, complete and with its original time |
| R3 | Mode, setpoint, ARRIVO and a planned return can be set from HA |
| R4 | A bad, slow or missing connection never changes the heating. Hard rules 1–6 stay as they are |
| R5 | No open port at the house or at home. No VPN on the thermostat |

**Hard rule 7 becomes:** *everything the house needs works offline. Internet may only add remote
reporting and remote requests; losing it changes nothing in the control.*

### The limit to know first

The 4G repeater is on only while someone is in the house. So with today's setup:

| | Repeater only on during visits | Repeater (or another uplink) always on |
|---|---|---|
| Live view and control from outside | During visits | Always |
| History of the empty weeks | Yes, sent at the next visit | Yes, live |
| Warm the house **before** arriving | Only with a return date set **before leaving** | Any time, from the phone |
| Alarm "the house is freezing" | No, known at the next visit | Yes |

No software can remove this limit. The design is the same for both columns, so the uplink can be
changed later without touching the firmware (open question Q1).

## 2. Design

```mermaid
flowchart LR
  subgraph House
    N[Room node] -- ESP-NOW --> B["Base (CYD)<br/>control + SD log"]
  end
  B -- "MQTT over TLS, outbound<br/>when there is Wi-Fi" --> M
  subgraph VPS
    M[Mosquitto] <--> R["tm-relay<br/>log mirror, SQLite,<br/>command envelopes"]
  end
  subgraph Home
    HM["HA's Mosquitto"] --> HA["Home Assistant<br/>+ history importer"]
  end
  HM -- "bridge over TLS, outbound" --> M
```

Both ends dial out to the VPS. The SD card is the source of truth for history, the base for the
state, and the VPS only stores and forwards.

### Options considered

| Option | Verdict |
|---|---|
| **MQTT over TLS to the VPS** | **Chosen.** One outbound connection, survives short windows, HA speaks it natively, the client is already in the pinned ESP-IDF |
| Tailscale on the ESP32 (MicroLink) | No. Its projects recommend an S3 with PSRAM; the CYD is a classic ESP32 without it. Unofficial client. It also gives a network path, not the offline history |
| WireGuard on the ESP32 | No. Lighter, but still needs a protocol on top for history and queued requests |
| Tailscale/WireGuard on a Pi in the house | Possible later for web page access. One more box to keep alive, not needed for R1–R3 |
| HTTPS uploads + polling | Works, but a second mechanism for live state and commands |
| VPS calls HA with an access token | No. A broken-into VPS would then control the home. HA's broker dials out instead |

## 3. At the house: Wi-Fi

The ESP32 has one radio. In AP + station mode the AP must use the router's channel, and it moves
there by itself ([Espressif, home channel](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/wifi-driver/overview.html#home-channel)).
ESP-NOW moves with it. This is the main risk to today's working system.

- **Set the repeater to a fixed channel 1**, the base's present channel, if it allows it. Then
  nothing moves. The rules below cover the case where it cannot.
- `radio_base.cpp` answers HELLO with the stored `g_channel`. **It must send the real current
  channel**, or a node that searches is sent back to the wrong one.
- After a move the node finds the base by itself: 3 failed reports (about 90 s), then a sweep.
  `hold_s` (20 min) covers the gap, so control does not notice.
- **Stay on the last channel** when the repeater disappears, and save it as the AP channel. Going
  back to 1 would make the node search at the start and end of every visit.
- **Looking for the repeater must not deafen the base.** Scan only the last known channel, once a
  minute, right after a node report has been answered (the next is due 30 s later). Scan all
  channels at most every 15 min, and not while a phone is on the AP or pairing is open.
  Never use the core's auto-reconnect, which scans freely.
- Up to 3 saved networks. If the repeater's own network is 192.168.4.x it clashes with the base's
  AP: detect it, show it, stay off that network.
- TX power is 11 dBm to keep the box cool. Use a separate higher value while connected (start at
  17 dBm) and log the signal strength.
- **The web page must answer only on the base's own AP.** Today port 80 would also open to
  everybody on the repeater's Wi-Fi, with no PIN (D28).
- NTP is a new, best time source. It must reach the node's RTC like phone time does
  (`timeSrcWire()`), so the clock stays right for the offline weeks.

## 4. On the base: `net` task

New `src/base/net.cpp` (Wi-Fi client, MQTT) and a pure C++ `lib/tm_sync` (file pieces, command
checks) with native tests. Low priority, core 0, talks to the rest only through `shared.h`:
reads the Snapshot, posts Requests. It can never touch the relay or block the control task.

Protection, because it shares the chip with the control:

| Guard | Value to start with |
|---|---|
| Free heap needed before a TLS connection | 60 kB, with two free blocks of 17 kB (tried, not guessed) |
| Drop the connection below | 20 kB free |
| Crash guard | 3 crashes, watchdog or brown-out resets in a row, each within 30 min with `net` on → `net` stays off 24 h, event logged |
| Back-off after a failed connection | 1, 2, 5, then 15 min |
| Off switch | RETE page on the screen, web page, console `net off` |

### Measured and checked

- Flash: base fw 0.10 uses 1 362 031 of 1 835 008 bytes (74.2 %), static RAM 82 756 of 327 680
  (last CI run). **Fw 0.11 with everything of this document:
  82.7 %** (317 kB left), static RAM 87 404 (compiled, not run).
- The pinned libraries include the MQTT client with TLS. TLS buffers are fixed at 16 kB in + 16 kB
  out, and pre-shared-key mode is not enabled, so a connection needs roughly 40–50 kB of heap
  (estimate). **The free heap on the real board is not known: gate G1 measures it first.**
- If G1 fails: (a) rebuild the libraries with dynamic TLS buffers (`custom_sdkconfig`); (b) move
  the network part to a second ESP32 (S3 with PSRAM) wired to the base's serial port.

### Topics (`tm/<device>/…`)

Formats: `lib/tm_sync/src/tm_sync.h` and `server/tm_relay/wire.py`; a test compiles the first and compares
them. Plain text with `;`, so the base needs no JSON parser.

| Topic | Direction | Content |
|---|---|---|
| `online` | base → | `1`; last will `0` (retained) |
| `state` | base → | JSON about once a minute and on change: temperatures, humidity, setpoint, mode, valve, billed minutes, alarms, node health, signal, firmware, clock (retained, with its unix time) |
| `log/list`, `log/data` | base → | Files and sizes; pieces of a file, see §5 |
| `log/want` | → base | File and byte the VPS needs next |
| `cmd` | → base | Request envelope, see §6 |
| `ack` | base → | `applied`, or `rejected` + reason |

About 1 MB of live data a day, plus the logs once.

## 5. History that survives offline weeks

The SD card already holds a line a minute, about 230 kB a day (measured lines + the fw 0.10 columns).
The files are copied to the VPS byte for byte.

1. On connecting, the base sends the list of its log files with their sizes (small pages, card id).
2. `tm-relay` compares it with its copy and asks: *file X from byte N*.
3. The base answers with pieces of at most 1 kB of raw file, each with offset and CRC-32.
4. `tm-relay` accepts a piece **only if its offset is exactly the size it already has**, writes it
   to disk, then asks for the next. No answer: it asks again.
5. `state` carries the sizes of today's files, so new lines are fetched as they appear.

So a lost, repeated or reordered message can leave neither a gap nor a duplicate, and the base
keeps no sync state. It also catches an older file that grew late (clock wrong, then corrected).
Oldest first; state messages go before pieces. One 1 kB piece per 150 ms round trip is about
6 kB/s: **30 offline days in about 20 minutes** (calculated). A cut only pauses it.

Changes needed on the SD card, so files only grow and never change name:

| Today | Change | Why |
|---|---|---|
| `events.csv` rotates to `events-old.csv` | One file a day, `/log/ev-YYYY-MM-DD.csv` | After a rename the VPS copy would no longer match |
| `notime.csv` shared by all boots | `/log/nt-<boot>.csv`, plus an anchor line when the clock gets set | The VPS can then work out the real times |
| No boot number in the lines | New columns `boot`, `time_src` after `node_err_total` | Lines written with an unknown or approximate clock get their real time as soon as the same boot has a good one |
| — | `/log/card.id`, random, made once | A swapped card starts a new history |

`tm_logs.py` and `pull_sd.py` must read both the old and new names. `sim-*` files are not sent.
Housekeeping stays as it is (oldest daily files go when the card is 90 % full, years of logs). A new,
empty VPS copies the last 60 days first, then the rest.

**In HA.** HA cannot insert old minute values into an entity's normal history. It does accept
hourly long-term statistics for the past, so a small integration (`custom_components/termomade`)
receives closed hours from `tm-relay` and calls `async_add_external_statistics`: room temperature,
humidity, setpoint, billed minutes. Writing an hour twice replaces it, so repeats are harmless. The integration
reads the hours back from the database before it confirms them; unconfirmed hours are sent again.
The call needs `mean_type` and `unit_class`
([HA developer blog](https://developers.home-assistant.io/blog/2025/10/16/recorder-statistics-api-changes)).
Minute detail stays on the VPS (exact SD files + SQLite), where `tm_logs.py` works unchanged.

## 6. Remote operation

HA sends a plain value. `tm-relay` wraps it with a number that only grows, the time issued and an
expiry, and hands it over **only when the base is online**; nothing waits in the broker. The base decides:

1. Clock not trustworthy → reject.
2. Expired → reject. Mode, setpoint, ARRIVO and boost expire after **30 min**, so a tap made
   weeks ago can never heat the house at the next visit.
3. Number not higher than the last one (saved in NVS) → ignore. A repeated ARRIVO would otherwise
   start a second billed hour.
4. Someone changed the thermostat by hand after the request was issued → reject. **The person in
   the house wins.**
5. Otherwise post the same Request as the touch screen. Clamps, OFF_MIN and ON_MIN apply as always.

| Allowed remotely | Not remotely |
|---|---|
| Mode · setpoint 5–25 °C · ARRIVO (at most once in 6 h) · boost ≤ 60 min · stop boost · end window pause · planned return | Parameters, learning, simulation, factory reset, clock, pairing |

**Planned return (closes D23).** "Back on Friday 18:00": the house stays on VIA and warms up in
time, with the efficient recovery. Default lead 18 h, the best trade-off in the arrival study
([04 §5.1](04-control-algorithm.md)). Set on the screen, the web page or HA; saved in NVS; **works
fully offline once set**. It is dropped 24 h after the return time if nobody touched the thermostat,
and the house goes back to VIA. Needs a valid clock: if it is lost, stay on VIA and show it.

**In HA** (all entities come from the integration, nothing is created by the VPS): one device with a `climate` entity (AUTO / GIORNO / NOTTE / VIA / OFF), ARRIVO button,
return date, sensors, *last seen*, *history complete up to*, and *last request: waiting / applied /
rejected / expired*. While offline the live sensors show unavailable instead of a frozen old value, and
the setpoint cannot be changed. The return date can still be sent: `tm-relay` keeps it until the base is online or the date has passed.

## 7. VPS and home

**VPS:** Mosquitto + `tm-relay` (Python, systemd, own user, SQLite). Only the MQTT TLS port is
public; SSH stays on the private network.

- Everything is made by `server/tmctl.py` from one file, `site.toml`. **Address first, domain later:** set
  `domain`, run it again; keys, passwords and data stay, the old address stays valid, and the thermostat
  and HA need only the new name.
- Own certificate authority (EC P-256): no domain or renewals needed. The CA key is kept offline.
  The base checks the server against it. Host and port are settings, so the VPS can move.
- One login each for base, relay and HA's bridge, with an access list: the base can write only its own
  topics, HA can write only requests. No anonymous access; limits on connections and message size.
- Logins are entered on the base's web page (own AP only) and kept in NVS, never in the repository.
- Nightly copy of the mirror and SQLite to a machine at home.

**Home:** HA's Mosquitto gets a bridge file through its `customize` folder. It carries only the
TermoMade topics, so a broken-into VPS cannot publish anything else into HA. Requests cross
with QoS 0, so they are not queued while the link is down. Broker logins at home must be strong
before the bridge is switched on.

**Alerts (HA):** room under 5 °C, sensor lost, SD error, thermostat restarted by a crash. Silence is an
alert only if the uplink is always on. After an absence: one summary (lowest temperature, alarms, billed
minutes).

## 8. State of the work

| Step | Content | State (2026-12-28) |
|---|---|---|
| **S0** | Build repaired (LovyanGFX 1.2.34 by Git tag) | Done, CI green. **Open:** the overnight fixes F1–F5 and docs 15, 16 are not merged; bench run 2 not done |
| **S1 / G1** | Heap report: console `status`/`net`, web page Rete, `heap_min` in the state | Written. **To measure on the CYD** |
| **S2** | Wi-Fi client, channel handling, NTP, web page on own AP only, RETE page, guards | Written. Rules unit-tested; **radio behaviour not tested** |
| **S3** | VPS: broker, certificates, access list, `tm-relay`, backup | Done. Installer run once on Ubuntu 24.04 with systemd stubbed. **Not on your VPS** |
| **S4** | SD file changes, log copy, live state | Relay side done: byte-identical after 50 cuts on a line losing, repeating and reordering 15 % of messages. **Card side compiled only** |
| **S5** | Bridge, HA integration, history import, examples | Done against a test HA 2026.10 and real brokers. **Not installed in your HA** |
| **S6** | Remote requests, planned return | Rules unit-tested, also through the real chain; pages rendered and browser-tested. **Not on the CYD** |
| **S7** *(optional)* | Remote firmware update, signed | Not started |

### Tests that must pass before it goes to the house

- Pull the repeater during: connection, TLS handshake, log piece, request. No reset, no missed control tick.
- Repeater without internet; wrong password; wrong certificate; VPS down for 24 h.
- Repeater on channel 11, then 1, then off: node back within 3 min each time, no LIMP.
- Old, repeated, expired and out-of-range requests: none changes anything.
- Request during OFF_MIN: the valve waits.
- Power cut in the middle of the sync; SD card swapped; clock unknown for a day.
- 72 h soak with a flapping connection: relay events identical to the rules, lowest heap steady.

## 9. Review of this plan

Problems found while checking a first version against the code, and what changed:

| First idea | Problem | Now |
|---|---|---|
| HA keeps the latest request (retained) | An old tap would heat the house weeks later | Expiry, growing number, local change wins |
| Base remembers what it has sent | Lost or wrong after a card swap or VPS rebuild | The VPS compares and asks for what it lacks |
| One position in the list of files | An older file that grows after a clock correction is missed | Every file is compared by size |
| Send log lines as messages | Duplicates and gaps after a cut; order lost | Raw file pieces at exact offsets |
| Feed old values to the HA sensors | HA stamps them with the arrival time | Hourly statistics import |
| Return to channel 1 when offline | The node searches twice per visit | Stay on the last channel |
| Normal Wi-Fi reconnect | Constant scanning; the base misses node reports all winter | Timed single-channel look |
| Let the relay write into HA with a token | VPS break-in = control of the home | Bridge from inside, few topics |
| "Offline" alarm | Would be on most of the year | Only with an always-on uplink |

## 10. Questions for Andrea

| ID | Question | If unanswered |
|---|---|---|
| **Q1** | Can the 4G repeater (or a small 4G router with its own SIM) stay on all winter? Only this gives pre-heating from the phone and freeze alarms | Visits only |
| Q2 | Repeater model: can its Wi-Fi channel be fixed to 1? What network range does it use? | Channel handling of §3 |
| Q3 | ~~Which VPS~~ → it will be reset and get a domain; both are settings (2026-12-28) | — |
| Q4 | When can a CYD be connected for §11? | The rest can be set up meanwhile |
| Q5 | Who may operate it from HA besides you? | Only you |

## 11. First run on the CYD

In this order; stop at the first failure. Note the numbers in this table.

| # | Do | Expect |
|---|---|---|
| 1 | Copy the SD card. Flash base fw 0.11 over USB (node firmware unchanged), network still off. `status` after 1 h | Works as fw 0.10. Write down heap free / lowest / largest block |
| 2 | `ls` on the console | New files `ev-<date>.csv`, `card.id`; the day file has `boot,time_src` at the end |
| 3 | RITORNO: set a return 19 h ahead with the house on VIA, or `return <date> <time> 1` one hour and a few minutes ahead | VIA until the lead time, then AUTO with pulses only, event "planned return: heating starts" |
| 4 | Web page > Rete: a phone hotspot as Wi-Fi, no server. *Accendi rete* | "Wi-Fi ok, manca il server"; clock source "internet" |
| 5 | Watch the node for 30 min; switch the hotspot off and on; try another channel | Node back within 3 min each time, never LIMP. From the hotspot's side, the thermostat's page does not open |
| 6 | **G1:** `server/tmctl.py` on any Linux PC in the same network with its address in `site.toml`; paste `thermostat.txt` | "Collegata al server". `status`: lowest heap ≥ 20 kB with screen, web page and node busy. If not: §4, fallback (a) |
| 7 | Leave it 24 h, hotspot on and off | No reset, heap steady, copy on the server identical to the card (`sha256sum`) |
| 8 | The tests of §8 that need hardware | |
