# 10 — Roadmap & decisions

## Decisions

### Answered (2026-11-09)

| ID | Question | Answer → consequence |
|---|---|---|
| D1 | What does the old thermostat switch? | **230 V, 3 wires: common / open / close** → one SPDT relay: COM = L, NO = OPEN, NC = CLOSE |
| D2 | Valve actuator? | **Coster CDK 068**, motorised 3-point, ~30 s to open (aux switch at mid-stroke; 60 s full stroke) |
| D3 | Meter / billing? | **Yearly fuel split by valve hours × apartment size** → pure time, savings are real |
| D4 | Internet at the house? | **None** → AP only, RTC on the room node + phone time sync, local-only Android app |
| D7 | Rooms / sensors | **One big room + bathroom, one zone.** Second sensor **on the CYD**, fused with the room node |
| D10 | GitHub repo | **Phoenix1o1/ThermoMade**, local folder linked as a git clone |
| D5 | CYD variant | **2-USB board (USB-C + micro-USB) → ST7789 driver** (RGB order / inversion confirmed on the boot colour test) |
| D9 | Toolchain | **PlatformIO + pioarduino** (core 3.3.12 / IDF 5.5), native unit tests |
| D19 | Room sensor | **Both, selectable at build time:** SHT4x (`node_sht4x`, recommended) or DHT22 (`node_dht22`). DHT11 not supported (1 °C steps) |
| D20 | CYD local sensor | **DS18B20** on GPIO 27 (1-Wire) |
| D22 | Arrival at the cold house | **ARRIVO button: AUTO + valve forced open 60 min (stops within 2 °C of the setpoint), then efficient pulse recovery.** Chosen from `tools/sim/arrival_study.py` ([04 §5.1](04-control-algorithm.md#51-arrivo-arriving-at-the-cold-house-decided-2026-11-09-with-toolssimarrival_studypy)). Continuous heating until warm would cost ~8.5 billed hours more per arrival |
| D26 | OFF button | **On Home** (top bar), two taps to confirm (2026-11-11) |
| D27 | Next feature | **Web page + JSON API** first; planned return (D23) low priority: the return date is rarely known |
| D28 | Web access protection | Wi-Fi password only for now (no PIN); revisit with the Android app |
| D13 | Neutral in the 503 box | **Andrea will bring neutral to the box** (2026-11-12) |
| D18 | Relay module input | **Active-LOW** (2026-12-03): Andrea's module has an optocoupler input and a VCC/JD-VCC jumper; on the bench it was ON with the firmware asking OFF. `TM_RELAY_ACTIVE_HIGH=0`, **10 kΩ pull-UP** on IN (no pull-down), JD-VCC jumper removed: VCC = 3.3 V, JD-VCC = 5 V ([05](05-hardware.md#relay-module-input-which-kind-decision-d18)) |
| D29 | Room sensor part | SHT31-D is fine (build `node_sht31`); DS3231 confirmed |
| D30 | Warm-up style | **Selectable profile ECO / BALANCED / PERFORMANCE, default BALANCED** (far from the setpoint: valve open; close: pulses). Costs ~7 billed hours more than ECO per cold arrival, same on ordinary days ([04 §5.0](04-control-algorithm.md)) |
| D24 | Light sensing | **CYD's own LDR** (GPIO 34), sampled with the screen dark, self-learning scale → auto-brightness + log. No extra sensor (a BH1750 on the room node only if calibrated lux is ever needed) |
| D32 | Sensor gaps | **Validity time 20 min** (`hold_s`): a silent sensor's last value keeps controlling (integral frozen, "(stima)"), then LIMP; LIMP follows the **learned day profile** (48 half hours, after 3 days) capped at 0.30 (2026-12-05, [04 §1, §6](04-control-algorithm.md)) |
| D33 | Open window / steam | **Pause heating 20 min** on a 0.6 °C drop in 10 min (tap to resume); steam = advice only (2026-12-05, [04 §6.3–6.4](04-control-algorithm.md)) |
| D34 | Status LED | CYD RGB LED on the back (or a WS2812 on a free pin): red fault, amber warning, cyan window, orange heartbeat while heating, blue breath idle; all adjustable, can be switched off (2026-12-05, `led.h`) |
| D35 | Remote updates (offline) | Base: web upload, or from the SD card (`/fw/base_cyd.bin`), always with the on-device 10-min window and bootloader rollback (confirmed after 2 min). Node: OTA from the base's SD card over the base's Wi-Fi (`node ota`). Web page replaceable from `/www/index.html` (2026-12-05) |
| D37 | Back of the box | **Flat plate flush on the wall**; PSU, relay and terminal block tied down in the 503 box itself (no printed pocket). Box 3 mm deeper (22.5 mm) for easier wiring; optional big access hole over the 503 box (`access_hole`); `mains_pocket = true` keeps the v1 pocket as an option (2026-12-07, [13](13-enclosure.md)) |
| D36 | Heat in the enclosure | CPU 80 MHz while the screen is off, Wi-Fi TX power setting (11 dBm default), chip temperature logged (2026-12-05) |
| D38 | Remote access (**built 2026-12-28, not yet run on hardware**) | The house has a 4G repeater, on only during visits (updates D4). Base → MQTT over TLS → private VPS ← bridge ← Home Assistant; SD logs copied in full after offline weeks; remote requests expire and never beat a local change. No VPN on the CYD. VPS and domain are settings ([17](17-remote-access.md)) |
| D39 | Planned return (closes **D23**) | "VIA fino a …", 18 h lead, pulses only, offline; screen, web page or HA ([04 §5.2](04-control-algorithm.md)) |
| — | Extra requirements | Night setback schedule, Android app for the parents, screen off after 30 s, 2-part OpenSCAD box on the 503 box with PSU inside |

### Still open

| ID | Question | Why it matters | Default if unanswered |
|---|---|---|---|
| **D13** | **Is neutral (N) present in the 503 box?** | The PSU needs it. The old thermostat probably only had L/open/close | Blocking for the box. If no N: bring one in (electrician) or power via USB from a socket |
| D6 | On total sensor loss: LIMP or FAIL_OFF? | Freeze risk vs cost | LIMP |
| D8 | Condo plant hours? | Avoid billed minutes on cold water | 24 h |
| D11 | Radiators: number, material, TRVs? | Model calibration | Aluminium, TRVs open |
| D12 | Antifreeze setpoint while away | Freeze protection vs cost | 7 °C |
| D14 | Is the CDK 068 aux switch wired to the condo counter? | Only informative. We never touch it | Assume yes |
| D15 | UI language for parents | CYD + app text | Italian |
| D16 | Night setback: how cool, and when? Under time billing deep setbacks **cost** hours ([04 §5](04-control-algorithm.md#5-recovery-cold-start-morning-boost)) | Comfort vs cost | Comfort 20 °C 06:30–22:30, Night 18.5 °C, efficient recovery |
| D17 | Parents' phones: Android version? | App needs Android 10+ | Android 10+ |
| D21 | Touch calibration / panel colours of this CYD | **Colours decided 2026-11-29**: `TM_LCD_BGR=0` (BGR showed red/blue swapped on the bench). Touch defaults work | Touch `cal` only if taps land off target |
| **D23** | **Planned return ("VIA fino al …")?** Heat 18 h before arriving: arrive at ~18 °C for ~+1.8 billed hours, vs cold arrival (ARRIVO) or ~6.4 h less than heating flat out on arrival ([04 §5.1](04-control-algorithm.md#51-arrivo-arriving-at-the-cold-house-decided-2026-11-09-with-toolssimarrival_studypy)) | Comfort on arrival vs a little cost; return date must be set before leaving (no internet) | Not built; ARRIVO only |
| D25 | LDR hole in the front of the box | Light sensing needs it; the LDR works on GPIO 34 (measured 2026-12-03) | **On** (2026-12-03), position from the STEP model, to confirm with the fit test on the 2-USB board |

## Phases

### Phase 0 — Groundwork

- [x] Concept, control design, simulation, knowledge base
- [x] D1–D4, D7, D10 answered
- [ ] D13 (neutral) and site survey ([05](05-hardware.md#phase-0-site-survey-checklist)), photos into `hardware/wiring/`
- [ ] Last season's statement: hours → baseline
- [ ] Order parts ([BOM](05-hardware.md#bill-of-materials-mvp))

### Phase 1 — Bench spikes (de-risk)

- [ ] CYD: display + touch + **microSD together** (solved on paper: touch bit-banged; verify on the board), backlight off/wake on touch IRQ
- [ ] CYD: DS18B20 on GPIO 27 (verify that pin isn't the backlight on this board), relay on GPIO 22
      stays off through boot/flash/reset
- [ ] Room node: SHT4x + DS3231 on one I²C bus, ESP-NOW to the CYD AP (fixed channel), RTC time in
      telemetry
- [ ] Self-heating test: CYD sensor in a mock-up chamber vs room node vs reference thermometer (24 h)
- [x] Firmware image size: base v0.1 = 1.18 MB of a 1.75 MB OTA slot (web server still to add)
- [ ] Android: connect + bind to a no-internet ESP32 AP from the parents' phone model

### Phase 2 — MVP (control works in the house)

- [x] `tm_protocol`, `tm_control`, `tm_util` libraries + native unit tests (46 tests incl. hard-rule
      fuzz tests and golden vectors from the simulator)
- [x] Room node firmware v0.1 (telemetry, RTC, ACK, pairing, LED, SHT4x or DHT22) — compiles, not yet on hardware
- [x] Base v0.1: control task, valve FSM, PI + modulator, sensor fusion + learned offset, LIMP,
      NVS with CRC, watchdogs, time from node RTC / console, schedule with efficient recovery,
      humidity advice — compiles, not yet on hardware
- [x] Base UI v0.1: Home (Italian), screen off after 30 s, Diagnostics, serial console
- [x] Base v0.2: **ARRIVO** button (D22, decided by simulation), **8 hidden settings pages**
      (status, manual date/time, temperatures, schedule, sensors, screen, all parameters, system),
      **LDR light sensing** + auto-brightness, screens rendered on the PC by `tools/ui_preview`
- [x] Logging v0.1: SD per-minute CSV + events (RAM buffer and daily summary: later)
- [ ] **Bring-up on the bench** ([firmware/README.md](../firmware/README.md)): colour test, touch
      calibration, relay stays off through reset/flash, DS18B20, pairing, 24 h soak with a lamp or
      LED instead of the valve. **2026-12-04: first overnight bench simulation (18.4 h) passed
      OFF_MIN / ON_MIN / pulses-per-hour / setback / recovery / billed = model**, ended by a USB
      power event ([14 run 1](14-bench-test.md#run-1--2026-12-03-1643--2026-12-04-1104-184-h)).
      DS18B20 still not wired on the bench (`base-lost` alarm)
- [x] Follow-ups of bench run 1 (base fw 0.10 / node fw 0.4, 2026-12-05): billed counters saved
      live (the loss came from the simulation's frozen state, not from RAM-only counters); node
      sensor self-recovery + error counters; base logs node sensor errors/restarts
- [ ] Still open from run 1: sim warm-up before judging steady comfort; rerun with the PC logger
      and the `sim stop` restore check; a bench run of fw 0.10 (window pause, held readings, LED)
- [x] Base fw 0.10: validity time, day profile for LIMP, open-window pause, steam advice, status
      LED, power saving, node health/battery, OTA (web, SD, node), rollback guard, console
      `put` + `tools/bench/push_sd.py`, `tools/ota/tm_ota.py`. Node OTA verified on the bench
- [x] Base fw 0.9: console `ls` / `cat` + `tools/bench/pull_sd.py` (SD logs over USB, CRC-checked)
- [x] **Base v0.3: web page + JSON API** (status, controls, all parameters, schedule, screen; the phone sets the clock). Tested in a browser against a mock API, not on hardware
- [x] Time from the phone (web page) — until then: console `time` once, then
      the node's DS3231 keeps it
- [ ] Temporary enclosure (or v1 of the printed one) + safe mains wiring
- [ ] Install, run 1–2 weeks, then CLASSIC alternate days for the A/B comparison

**Done when:** MVP acceptance criteria in [01](01-requirements.md#acceptance-criteria-mvp) pass.

### Phase 3 — Comfort & family

- [x] **Enclosure v1** in OpenSCAD ([13](13-enclosure.md)): 2 parts, CAD interference-checked, STLs exported
- [ ] Fit test print with the real CYD, then the full box; adjust cradles to the real PSU/relay
- [ ] Web pages: simple (parents) + advanced; JSON API; CSV download; OTA
- [ ] **Android app v1** ([12](12-android-app.md)) + GitHub Actions APK build, installed on the parents' phones
- [ ] All CYD screens (Graph, Stats, Schedule, Sensors, Settings), buzzer
- [ ] Modes: Away until date (D23), plant hours. (Boost, ARRIVO and the fixed 1 h pre-heat are done)

### Phase 4 — Extensions

- [ ] Bathroom node + COLDEST policy for mornings
- [ ] Outdoor node + HDD on site + feed-forward
- [ ] Learned optimum start (warm-up rate)
- [ ] Pipe node + adaptive fill time + plant-off detection
- [ ] `tools/sim/fit.py`: calibrate the model from logs, re-tune; decide the night setback with data
- [ ] ESP-NOW encryption, node OTA

### Phase 5 — Season review

- [ ] Season hours/HDD vs last season. PULSE vs CLASSIC report. Valve cycles

## Risks

| Risk | Mitigation |
|---|---|
| No neutral at the 503 box | D13 first. Alternatives: bring N, or USB power from a socket |
| 230 V in a DIY box | Mains parts inside the 503 box, closed by the flat plate (D37), enclosed relay terminals, fuse, enclosed PSU, terminal block, ≥ 6 mm clearances, PETG/ASA (V-0 better). Electrician if unsure |
| Valve/actuator wear from 2–3× more cycles (each move = 60 s motor run) | Cycle counter, MAX_CYCLES_PER_HOUR, OFF_MIN ≥ 5 min |
| Night setback raising the bill | Efficient recovery + shallow default + measure both ways |
| Time lost after power cut | DS3231 on the room node + phone sync. Schedule falls back to Comfort if unknown |
| CYD sensor biased by box heat | Separate vented chamber, PSU in the 503 box, learned offset, screen off |
| Parents stuck if electronics fail | Keep the old thermostat as a spare. Short Italian "what to do" card next to the box |
| Condo rules | Only the thermostat is replaced. Actuator, aux switch and meter untouched |

## Code audit 2026-11-11 (independent review, firmware never run on hardware)

Fixed in base v0.2 / node v0.1 (48 native tests):

- Timeouts written as `(int32_t)(until - now) > 0` came back to life 24.9 days later (setpoint
  jumping to 5 °C, OFF needing one tap, CYD offset learning frozen). Now `tmu::Deadline`.
- A boost survived OFF/VIA; boost now also ends at setpoint + 2 °C.
- Boost / ARRIVO no longer force the valve with no valid sensor (LIMP rules apply).
- Sensor disagreement now trusts the **colder** sensor (a stuck warm reading can't hide frost).
- Stale sensors are latched (no "fresh again" after 49.7 days), median filter restarts.
- A settings reset no longer orphans the node or turns VIA into AUTO (`netid`, `mode` kept in
  their own NVS keys); the node returns to HELLO after 10 reports without the base's ACK.

Open (not fixed yet):

- Recovery cap: with BALANCED (default) the cap only applies within 1.5 °C of the setpoint; in ECO
  it still has no time limit (by choice: ECO means pulses only).
- `forgetAll()` is called from the UI task while the radio task runs (move to the radio queue).
- Node: worst-case loop time ~4.5 s vs the 5 s watchdog (DHT22 retry + rescan). Spread the rescan.
- Node RTC time is accepted without a jump limit once the manual time is older than 24 h.
- Check task stack high-water marks during bring-up.

## D31 — real house vs simulator (open, info from Andrea 2026-11-12)

- Diesel boiler, supply water plausibly **80–90 °C** (radiators too hot to touch). Model uses 75 °C.
- **2 large radiators + 1 in the bathroom.** One has a shoe rack in front (reduced output).
  Andrea plans to add **fans to both** by winter (more output per radiator).
- No measured warm-up time yet. Andrea's impression: the real house warms faster than the model.
- Staged, not run: `tools/sim/fast_house_study.py` (hotter water, stronger radiators, lighter house).
  Calibrate properly from the first real logs with `tools/analysis/tm_logs.py fit`.
