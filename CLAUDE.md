# CLAUDE.md — context for AI-assisted work on TermoMade

Read this first, then the doc that matches the task (index in `README.md`).
GitHub: `Phoenix1o1/ThermoMade`. Local folder name: `TermoMade`.

## What this is

A DIY thermostat for Andrea's mountain house. One big room + bathroom, one heating zone,
centralised condominium heating with very hot supply water. **Billing: the yearly fuel cost is
split by valve-open hours × apartment size** (pure time). **No internet on site.**
Strategy: **pulse the zone valve**. Open ≈ fill time (3 min), then closed while the radiators
release the heat. A PI controller picks pulse frequency first and pulse width only when needed.

- Valve actuator: **Coster CDK 068**, 230 V~, 3-point (common/open/close), 60 s stroke, flow from
  ~30 s. Its aux microswitch probably feeds the condo meter. **Never touch it.**
- Base: **ESP32-2432S028 "CYD", 2-USB variant (USB-C + micro, ST7789 display)** in a 2-part printed box on the old thermostat's **503 box**.
  UI, control, SPDT relay, **local DS18B20** (fused with the room node, learned offset), logging,
  Wi-Fi **AP only**, web pages + JSON API.
- Room node: **ESP32 DevKit + SHT4x (or DHT22, build-selectable) + DS3231 RTC** (system clock
  after power cuts), ESP-NOW every 30 s. Humidity → dew point + "too dry / too humid" advice.
- Parents: **Android WebView shell app** (binds to the no-internet AP), Italian simple page
  served by the base.
- Future: bathroom node, outdoor node, pipe node.

## Status

Phase 0 planning done (2026-11-09). D1–D5, D7, D9, D10, D19, D20, D22, D24 answered (CYD = 2-USB variant,
ST7789; PlatformIO; room sensor SHT4x or DHT22; CYD sensor DS18B20).
Enclosure v1 exists: `hardware/enclosures/termomade_box.scad` + STLs (not yet test-printed); flat back on the wall, mains parts in the 503 box (D37, 2026-12-07).
**Firmware written (2026-11-09): base v0.2, node v0.1, compiles, 46 native tests pass, NOT yet run
on hardware.** Base v0.3 adds the web page/JSON API (config on the fly, phone sets the clock). v0.2 = ARRIVO button (D22), 8 hidden settings pages (manual date/time, all
parameters), LDR light sensing + auto-brightness (D24). Bring-up: `firmware/README.md`.
**2026-11-29: base flashed on the real CYD.** v0.6 = Italian plain-word labels on AVANZATE, graph of
room temperature / setpoint / valve (tap the big temperature; 1–48 h, RAM ring `history.cpp`, also
on the web page), pulsing dots (blue = heat wanted, red = valve open), `TM_LCD_BGR=0` (D21 colours).
v0.7 = manual LIMP level (no valid temperature: −/+ choose OFF/10/20/30 %, Home + web + `limp`).
Node v0.2: also on **ESP8266** — `node8266_{sht31,sht4x,dht22}` (Wemos D1 mini / NodeMCU Amica) and
`heltec8_{sht31,sht4x,dht22}` (Heltec WiFi Kit 8 + OLED, `display.cpp`, U8g2). `radio.cpp` has an
ESP32 and an ESP8266 platform layer (`hal*` functions) under one shared pairing/retry logic.
**2026-11-30: protocol v2** — ESP-NOW frames signed with SipHash-2-4 (`TM_NET_KEY` in
`secrets.h`, `include/tm_netkey.h`), node boot counter + seq against replays; base and nodes must
be flashed together with the same key. Firmware upload only within 10 min of MANUTENZIONE → AGGIORNA BASE
(was SISTEMA → AGGIORNA FW before fw 0.10).
Settings in NVS one key per item (survive updates that add parameters).
**2026-12-03: relay module is active-LOW** (optocoupler, `TM_RELAY_ACTIVE_HIGH=0`, 10 kΩ pull-UP on IN).
**2026-12-03: bench simulation** (model room on the real relay, SIMULAZIONE page 8/9, docs/14).
**2026-12-04: bench run 1 analysed** (docs/14 "Run log"): hard rules and billed = model all pass
over 18.4 h; issues found: billed counters lost at a reboot during a simulation (frozen state saved,
fixed in 0.10), Heltec sensor went silent (no re-init, fixed in node 0.4), sim needs warm-up. **Base fw 0.9**: console `ls`/`cat` + `tools/bench/pull_sd.py` (SD logs over USB;
`cat` feeds the loop WDT, else an 80 kB file rebooted the base). Bench: CYD = COM3 (CH340),
Heltec = COM4 (CP210x); the first port open from Windows may reset the CYD.
**2026-12-05: base fw 0.10 / node fw 0.4** (session handoff: `HANDOFF.md`): sensor validity time
`hold_s` 20 min (held reading, integral frozen), learned **day profile** (48 half hours) used by LIMP,
**open-window pause**, steam advice, status **LED** (`led.cpp`), power saving (80 MHz with the screen
off, Wi-Fi TX power), node sensor self-recovery + error counters + battery (`bat cal`), nonce
re-pairing for a node whose boot counter went back, **remote updates**: web upload to SD, base flashes
itself from `/fw/base_cyd.bin` (rollback guard, confirmed after 2 min), node OTA from the base's SD
over its Wi-Fi (`node ota`, verified on the bench), `/www/index.html` overrides the page, console
`put` + `tools/bench/push_sd.py`, `tools/ota/tm_ota.py`. Shared Italian status texts
(`status_text.cpp`) for screen and web. Menu now 11 pages (LED E RISPARMIO, MANUTENZIONE).
**2026-12-28: base fw 0.11, compiled and PC-tested only:** remote access (`net.cpp`, `lib/tm_sync`, off by default),
planned return (`tm_return.*`, D39), SD files `ev-<date>.csv` / `nt-<boot>.csv`, `server/` (VPS), `ha/` (Home Assistant).
Design, state and first-run checklist: docs/17. LovyanGFX is pinned by Git tag (the registry dropped 1.2.34).
**Open: D13 (neutral in the 503 box?), D25 (LDR hole: on, position to confirm with the fit test)**
and others in `docs/10-roadmap.md`. Next: bench bring-up, then web server/JSON API, OTA, Android
app (Phase 3).

## Hard rules (do not break in code)

1. **OFF_MIN (default 300 s) is absolute.** Nothing may reopen the valve earlier: not boost, not
   manual commands, not setpoint changes, not a reboot (boot starts in lockout), not lowering
   `off_min_s` (the FSM latches ON_MIN/OFF_MIN at each transition).
2. **ON_MIN (default 180 s)** applies to every automatic close. Only user OFF, faults and
   plant-off may close earlier.
3. **Only the valve FSM touches the relay pin** (GPIO 22). Relay energised = L→OPEN,
   de-energised = L→CLOSE. Hardware pull to the inactive level (pull-UP: the module is active-LOW);
   safe through boot/flash/crash.
4. Total sensor loss → **LIMP** (open-loop at learned duty, capped at 0.30) by default, not OFF.
   The user may pick a manual LIMP level (OFF/10/20/30 %) on Home; it is never saved and resets
   to automatic when a sensor returns or at boot (docs/04 §6).
5. Setpoints are clamped to 5–25 °C at every input path.
6. Control logic (`firmware/lib/tm_control`) is **pure C++ with injected time**: no Arduino
   includes, unit-tested natively, behaviour matching `tools/sim/thermal_sim.py`
   (`PID`, `PulseModulator`, `TermoMade`, `Schedule`).
7. Everything the house needs works offline. Internet may only add remote reporting and remote requests;
   losing it changes nothing in the control (docs/17). `net.cpp` only reads the Snapshot and posts Requests.

## Key parameters (source of truth: `docs/04-control-algorithm.md` §7)

ON_MIN 180 s · OFF_MIN 300 s · tick 30 s · EMA τ 120 s · KP 0.6/°C · TI 120 min · TD 0 ·
I_BAND 1.0 °C (+ coast after setpoint decrease) · U_MIN 0.03 · U_CONT 0.90 · uc = 0.375 ·
STALE 300 s · I0 0.15 · MAX_CYCLES_PER_HOUR 8 · W_ROOM 0.7 · TAU_OFF 6 h ·
Comfort 20.0 / Night 18.5 / Away 7.0 °C · schedule Comfort 06:30–22:30 ·
heating profile ECO / BALANCED (default) / PERFORMANCE sets the three recovery_* params: BALANCED =
valve may stay open when > 1.5 °C below the setpoint, pulses only (u ≤ uc) when closer (docs/04 §5.0) ·
ARRIVO = AUTO + forced open 60 min (stop at sp − 2 °C), then efficient (docs/04 §5.1).

Modulator: u ≤ uc → ON = ON_MIN, OFF = ON_MIN·(1−u)/u; uc < u < U_CONT → OFF = OFF_MIN,
ON = OFF_MIN·u/(1−u); u ≥ U_CONT → continuous; u < U_MIN → no pulses.

Key finding: under time billing, **continuous ON is the expensive regime** (≈ 0.13 vs 0.47 kWh
per billed minute). Deep night setbacks increase billed time unless recovery is pulse-only
(docs/04 §5).

## CYD pins in use

Display HSPI 12/13/14/15/2, BL 21 (off after 30 s idle) · Touch 25/32/39/33/IRQ 36 (**bit-banged**,
so VSPI stays free for SD) · SD 18/19/23/5 · RGB 4/16/17 off (back side, invisible) · LDR 34 ·
speaker 26 driven LOW · **relay 22** · **DS18B20 27** (verify the backlight isn't on 27 for this
board) · 35 spare (input-only). All in `firmware/src/base/base_config.h`.

## Toolchain (D9: PlatformIO)

VS Code + PlatformIO, **pioarduino 55.03.312-1** (Arduino-ESP32 core 3.3.12 / IDF 5.5, pinned).
LovyanGFX drawn directly (no LVGL in the MVP), own XPT2046/SHT4x/DS3231 drivers,
OneWire/DallasTemperature, Adafruit DHT (node_dht22 only). Later: ESPAsyncWebServer (ESP32Async),
ArduinoJson 7. ESP-NOW via IDF `esp_now.h`; the **send callback signature changed in IDF 5.5**
(`const esp_now_send_info_t*`). Android: Kotlin WebView shell, APK built by GitHub Actions.

Commands (in `firmware/`): `pio test -e native` · `pio run -e base_cyd` · `pio run -e node_sht4x`
· `pio run -e node_dht22` · `pio run -e node8266_sht31` · `pio run -e heltec8_sht31`. After changing the simulator or the control spec, regenerate
`test/test_golden/golden_data.h` with `python3 tools/sim/gen_golden.py` (not `-I`).
On Andrea's Windows laptop (rebuilt after 2026-12-03): PlatformIO is `pip install platformio`,
run as `python -m platformio` **from PowerShell** (under Git Bash/MSYS it refuses to install
esptool). No host gcc, so `pio test -e native` doesn't run there (CI runs it). `firmware/include/secrets.h`
(radio key + AP password, must match the flashed node) was restored from the D: backup.

## Checking changes (do this, don't run steps by hand)

`tools/check.sh` runs everything and prints one PASS/FAIL line per step (unit tests, 3 builds,
warnings, golden vectors, screen render, web page in a browser against the mock, log tool).
`tools/check.sh --quick` skips the builds. CI (`.github/workflows/ci.yml`) runs the same on push.

## Firmware map

- `lib/tm_control` (`namespace tmc`): `Controller` = whole thermostat (params, schedule, fusion,
  PID, modulator, valve FSM, humidity, counters, events). Pure, unit-tested, golden-matched.
- `lib/tm_protocol` (`tmp`): ESP-NOW frames v1. `lib/tm_util` (`tmu`): CRC, decoders, dates.
- `src/base`: control task owns Controller + Settings + relay; UI/console/radio talk to it only
  through `shared.h` (request queue, schedule mailbox, Snapshot). `ui.cpp` = Home,
  `ui_menu.cpp` = hidden pages (long-press clock), `light.cpp` = LDR, `web.cpp` + `web_page.h` =
  web page/JSON API at 192.168.4.1 (ESPAsyncWebServer; test with `tools/web_mock/mock_server.py`).
- UI changes: render with `tools/ui_preview/build.sh` (real UI code on the PC → `docs/img/ui/`)
  and look at the PNGs before committing.
- Bench simulation (docs/14): `lib/tm_control/src/tm_plant.*` (`tmc::Plant`, port of the
  `thermal_sim.py` plant, `test/test_plant`) + `src/base/sim.cpp`, driven by the real relay;
  page SIMULAZIONE, console `sim`, logs `/log/sim-*.csv`, PC logger `tools/bench/overnight_log.py`,
  SD read-back `tools/bench/pull_sd.py` (console `ls`/`cat`), run data in `tools/bench/runs/`.
- `tools/sim/arrival_study.py`: arrival scenarios; `ForcedStart` in `thermal_sim.py` mirrors
  `Controller::arrive()` (golden-tested).
- Remote access (docs/17): `lib/tm_sync` (`tmy`; `tms` is a C struct like `tm`) = wire formats, request checks, scan plan,
  crash guard, pure and unit-tested; `src/base/net.cpp` = Wi-Fi client + MQTT task. The Python tests in `server/tests`
  compile `tm_sync`, so change both sides together. Public repo: never commit `server/site.toml`, `secrets/`, `out/`.
- `src/node`: room node (SHT4x | DHT22 + DS3231); `battery.cpp` (A0, calibrated with `bat cal <mV>`),
  `ota.cpp` (update from the base), sensor self-recovery in `sensors.cpp`.
- Base fw 0.10 additions: `led.cpp` (status LED), `status_text.cpp` (Italian status/info lines used by
  `ui.cpp` and `/api/status`), `fw_update.cpp` (SD update + rollback confirmation), `logger.cpp`
  `put*` (console file upload), `tm_dayprofile.*` / `tm_window.*` in `lib/tm_control`.

## Andrea's preferences relevant here

- Enclosures/3D parts: **parametric OpenSCAD** with live preview, **no small radii/fillets**
  (chamfers or large radii). Spec: `docs/13-enclosure.md`.
- Parent-facing UI in Italian. Docs and code in English.
- Plan before code. Keep docs in sync when decisions change: decisions table in
  `docs/10-roadmap.md`, parameter table in `docs/04`.

## Conventions

C++17, units in names (`_c`, `_s`, `_ms`), monotonic `uint32_t` ms with unsigned subtraction,
no `String` building in hot paths, no blocking delays outside `setup()`, secrets in git-ignored
`firmware/include/secrets.h`. Protocol structs only in `firmware/lib/tm_protocol`, frames ≤ 250 B.

## Where things are

- Legacy sketch + review: `reference/legacy/Termostato.ino`, `docs/11-legacy-review.md`
- Simulator: `tools/sim/thermal_sim.py`; results/plots: `docs/img/`
- Android app plan: `docs/12-android-app.md`; enclosure: `docs/13-enclosure.md`,
  `hardware/enclosures/termomade_box.scad` (CYD geometry from the community STEP model, see doc 13)
