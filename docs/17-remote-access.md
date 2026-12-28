# 17 — Remote access: the house → private VPS → Home Assistant

Status: **plan, ready to implement, nothing built** (2026-12-28). Numbers 15 and 16 are left free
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
| Free heap needed before a TLS connection | 60 kB, with two free blocks of 17 kB |
| Drop the connection below | 20 kB free |
| Crash guard | 3 crashes or watchdog resets within 30 min with `net` on → `net` stays off 24 h, event logged |
| Back-off after a failed connection | 1, 2, 5, then 15 min |
| Off switch | RETE page on the screen, web page, console `net off` |

### Measured and checked

- Flash: base fw 0.10 uses 1 362 031 of 1 835 008 bytes (74.2 %), static RAM 82 756 of 327 680
  (last CI run). A test build with the MQTT + TLS client
  linked in adds 115 kB of flash (**80.5 %**, 358 kB left) and 1.8 kB of static RAM (2026-12-28,
  compiled only, not run).
- The pinned libraries include the MQTT client with TLS. TLS buffers are fixed at 16 kB in + 16 kB
  out, and pre-shared-key mode is not enabled, so a connection needs roughly 40–50 kB of heap
  (estimate). **The free heap on the real board is not known: gate G1 measures it first.**
- If G1 fails: (a) rebuild the libraries with dynamic TLS buffers (`custom_sdkconfig`); (b) move
  the network part to a second ESP32 (S3 with PSRAM) wired to the base's serial port.

### Topics (`tm/<device>/…`)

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
| No boot number in the lines | New last columns `boot`, `time_src` | `(boot, uptime_s)` identifies a minute even if the clock was wrong |
| — | `/log/card.id`, random, made once | A swapped card starts a new history |

`tm_logs.py` and `pull_sd.py` must read both the old and new names. `sim-*` files are not sent.
Housekeeping stays as it is (oldest daily files go when the card is 90 % full, years of logs). A new,
empty VPS copies the last 60 days first, then the rest.

**In HA.** HA cannot insert old minute values into an entity's normal history. It does accept
hourly long-term statistics for the past, so a small integration (`custom_components/termomade`)
receives closed hours from `tm-relay` and calls `async_add_external_statistics`: room temperature,
humidity, setpoint, billed minutes. Writing an hour twice replaces it, so repeats are harmless.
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

**In HA:** one device with a `climate` entity (AUTO / GIORNO / NOTTE / VIA / OFF), ARRIVO button,
return date, sensors, *last seen*, *history complete up to*, and *last request: waiting / applied /
rejected / expired*. While offline the live sensors show unavailable instead of a frozen old value, and
the setpoint cannot be changed. The return date can still be sent: `tm-relay` keeps it until the base is online or the date has passed.

## 7. VPS and home

**VPS:** Mosquitto + `tm-relay` (Python, systemd, own user, SQLite). Only the MQTT TLS port is
public; SSH stays on the private network.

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

## 8. Implementation order

Each step is one branch and PR, usable alone, and leaves the thermostat working.

| Step | Content | Done when |
|---|---|---|
| **S0** | Repair the build: PlatformIO dropped LovyanGFX 1.2.34, so a clean build of `main` fails. Pin the Git tag instead. Decide on the unmerged overnight fixes (docs 15, 16) first, because they touch the same files. Finish bench run 2 on fw 0.10 | CI green from an empty cache |
| **S1 / G1** | Heap report (free, lowest, largest block) and a TLS connection test on the real CYD with screen, web page, SD and node all busy | ≥ 20 kB stays free for 24 h, else fallback (a) or (b) of §4 |
| **S2** | Wi-Fi client, channel handling, NTP, web page on own AP only, RETE page, guards | Node loses no more than 4 reports at a channel change; none during 24 h without repeater, beyond today's rate |
| **S3** | VPS: broker, certificates, access list, `tm-relay`, backup. Tested with a simulated base | Tests pass with messages dropped, repeated and reordered |
| **S4** | SD file changes, log sync, live state | Copy on the VPS identical to the card (SHA-256) after 50 random cuts |
| **S5** | Bridge, HA entities, history importer, dashboard | A simulated 14-day gap is filled in HA |
| **S6** | Requests, then planned return (simulator and golden vectors first, then C++) | Tests below |
| **S7** *(optional)* | Remote firmware update: signed image fetched to the SD card, then the existing update with rollback | Unsigned or cut image refused |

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
| **Q1** | Can the 4G repeater (or a small 4G router with its own SIM) stay on all winter? Only this gives pre-heating from the phone and freeze alarms | Plan for visits only |
| Q2 | Repeater model: can its Wi-Fi channel be fixed to 1? What network range does it use? | Channel handling of §3 |
| Q3 | Which VPS, its system and free memory? Can its provider firewall open one port? | Checked at S3, before any change |
| Q4 | Which CYD can be used for G1? | S3 can go ahead meanwhile |
| Q5 | Who may operate it from HA besides you? | Only you |
