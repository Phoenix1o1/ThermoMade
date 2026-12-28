# 07 — User interface

Users: **Andrea** (setup, tuning, diagnostics) and **his parents** (daily use: see temperature,
warmer/colder, day/night/away, arrival). Everything on the CYD is **Italian** (D15), including
the hidden pages, so the parents can also set the clock after a long power cut. Firmware
parameter names stay in English (they are code names). Code, logs and docs are in English.

## CYD touch screen (320×240, landscape)

Drawn directly with LovyanGFX (`src/base/ui.cpp` Home, `src/base/ui_menu.cpp` hidden pages).
The screenshots below are rendered **from the real firmware code** on a PC by
`tools/ui_preview/build.sh` (same fonts and layout as the device; colours on the real panel
depend on the TM_LCD flags, see `firmware/README.md`).

### Screen power and brightness

- **Backlight fully off after 30 s without touch** (10–255 s, page SCHERMO). 120 s while a hidden
  page is open. Dark room at night.
- **The first touch only wakes the screen** and is never taken as a button press, so you can't
  change the setpoint by accident in the dark. A press needs two consecutive touch samples
  (~30 ms): single-sample blips are ignored.
- **Auto-brightness (default on):** the CYD's own light sensor (LDR, GPIO 34, front, left of the
  display) is read every 2 s **while the screen is dark** (the backlight would otherwise light up
  the sensor). On wake-up the backlight is set between "Luminosita al buio" (12) and "Luminosita
  massima" (180) according to the room light. The light scale learns itself from the brightest
  and darkest readings of the last days. Needs the LDR hole in the front of the box
  ([13](13-enclosure.md), `ldr_hole`).
- The RGB LED on the back is a status light (heartbeat while heating, amber/red on problems):
  page **LED E RISPARMIO**, `led.h`.

### Home (the only screen the parents need)

<img src="img/ui/home_auto.png" width="320"> <img src="img/ui/home_auto_dry.png" width="320">

- Big number: room temperature (orange while the valve is open). Under it the humidity
  (`Umid. 41%`). `(stima)` next to it (orange) while the room sensor is silent and its last
  reading (up to 5 min old) is still used.
- **Impostata**: the setpoint. −/+ step 0.5 °C, auto-repeat when held, shown immediately and
  confirmed by the controller within 1 s. In AUTO it is a temporary override until the next
  schedule change (the label reads `Impostata (modif.)`); in GIORNO/NOTTE/VIA it changes that
  mode's temperature (saved 10 s after the last change). VIA is capped at 12 °C. Disabled in OFF.
- Top bar: mode (`AUTO - Giorno`, `AUTO - Preriscaldo` = morning preheat, `FORZATO 42'` = forced
  hour from SISTEMA, `ARRIVO 52'`) and the clock (`--:--` in red when the time is not set). Long
  texts switch to the narrower regular font so they never run into the OFF button.
- Two small **pulsing dots** left of the clock: **blue** = heating wanted (a pulse is running or
  scheduled), **red** = valve open right now. Both hidden = no heat requested.
- **Graph**: tap the big temperature (small chart sign next to the humidity). See below.
- Status line (`status_text.cpp`, the same text as on the web page): `Riscaldamento: chiude tra
  m:ss`, `Riscaldamento continuo`, `In pausa: riscalda tra m:ss`, `Pausa valvola: riapre tra m:ss`
  (OFF_MIN lockout), `Nessuna richiesta di calore`, `Avvio: attendo i sensori...`,
  `Spento: premi AUTO per riaccendere`, `Arrivo: riscaldo al massimo, m:ss`,
  `Arrivo: la valvola apre tra m:ss`, `Finestra aperta? Pausa ancora m:ss`. If a touch could not be
  delivered to the control task (request queue full) it reads `Comando non arrivato: riprova` for
  3 s and the optimistic value is dropped.
- **Open window** (fast temperature drop, heating paused): the info line turns teal and reads
  `Chiusa? Tocca qui per riscaldare`. Tapping it sends `ResumeWindow` (the pause ends at once;
  the line shows `Riprendo il riscaldamento...` until the controller confirms). The line is a
  button only in that state.

  <img src="img/ui/home_window.png" width="320"> <img src="img/ui/home_window_tapped.png" width="320">
- **No valid temperature (LIMP)**: the label `Impostata` becomes `Manuale` (orange) and the big
  value shows the blind heat level (`15%` learned, or `OFF`). **−/+ step OFF / 10 / 20 / 30 %**;
  OFF closes the valve at once. Status line `Stima: aperta il 15% del tempo`,
  `Giornata tipo: aperta il 22% del tempo` (duty from the learned day profile),
  `Manuale: aperta il 10% del tempo` or `Senza sensori: valvola chiusa`. Back to automatic when a
  sensor answers again or after a reboot ([04 §6](04-control-algorithm.md#6-fallback--limp)).

  <img src="img/ui/home_limp.png" width="320"> <img src="img/ui/home_limp_profile.png" width="320">
  <img src="img/ui/home_limp_off.png" width="320">
- Info line, red banner (highest first): `Nessun sensore: scegli tu il calore` /
  `Nessun sensore: uso la giornata tipo` (LIMP), `Sensore muto: uso l'ultimo valore` (held
  reading), `Sensore guasto: provo a riavviarlo`, `Sensore stanza non risponde`,
  `Sensori in disaccordo`, `Ora non impostata: tieni premuto l'ora`, `Valvola aperta da molto
  tempo`, `Superato il limite giornaliero`. Otherwise advice (normal background):
  `Ricarica il sensore: batteria 8%`, `Vapore: arieggiare 5 minuti` (fast humidity rise),
  `Aria umida: arieggiare 5-10 min` (> 60 %), `Aria secca: umidificare` (< 35 %),
  `Scheda SD assente: niente registro`. A purple `SIMULAZIONE` line comes before all of them.
  Every line must fit in 308 px: the preview harness warns about any that does not.

  <img src="img/ui/home_held.png" width="320"> <img src="img/ui/home_steam.png" width="320">
  <img src="img/ui/home_low_battery.png" width="320"> <img src="img/ui/home_no_time.png" width="320">
- Mode buttons AUTO / GIORNO / NOTTE / VIA (the lit one is looked up by button id). **OFF** is a
  button with a light rim in the top bar: the first tap turns it red (`OK?`), a second tap within
  3 s switches the heating off (antifreeze stays active). It stays red while off and the status
  line says `Spento: premi AUTO per riaccendere`; any mode button or ARRIVO switches the heating
  back on.

  <img src="img/ui/home_off_confirm.png" width="320"> <img src="img/ui/home_off.png" width="320">
- The UI keeps the last snapshot that had data: if reading the shared snapshot times out
  (`seq == 0`), the screen and −/+ keep using the previous one (−/+ can never act on default
  values, e.g. set 5 °C).
- No accented letters on screen (the built-in fonts are 7-bit).

### Graph (tap the room temperature)

<img src="img/ui/graph_6h.png" width="320"> <img src="img/ui/graph_48h.png" width="320">

Title: today's valve time, what the bill counts (`Oggi: aperta 34 min (9 volte)`, or
`Oggi: valvola aperta ...` when it fits; reset at midnight and at reboot). Room temperature
(white), setpoint (orange steps) and a red strip where the valve was open (bar height = share of
the time open). Range buttons **1h 3h 6h 12h 24h 48h** (38 px tall, the lit one is the range
shown), X back to Home. Clock times on the axis when the time is set, `-N h` otherwise. The y
axis follows the data (whole degrees).
Data: RAM ring buffer in `history.cpp`, one point every 2 min, 48 h (~8.6 kB), **empty after a
reboot** (the SD card keeps the full per-minute log). Redrawn every 30 s while open; the screen
timeout still applies. The same graph is on the web page (`GET /api/history?h=6`).

### ARRIVO (arriving at the cold house)

<img src="img/ui/home_via.png" width="320"> <img src="img/ui/home_arrivo.png" width="320">

While the house is in **VIA** (or SPENTO) the VIA button becomes an orange **ARRIVO** button (dark text).
Leaving: press VIA. Arriving: press ARRIVO in the same place. ARRIVO switches to AUTO and opens
the valve fully for **60 min** (stops earlier once the room is within 2 °C of the setpoint), then
normal pulses with efficient recovery. Why 60 minutes and why it can't make a 7 °C house warm in
an evening: [04 §5.1](04-control-algorithm.md#51-arrivo-arriving-at-the-cold-house-decided-2026-11-09-with-toolssimarrival_studypy).
Pressing AUTO or GIORNO instead also ends VIA, without the forced hour.

## Hidden settings (long-press the clock 2 s)

Hold the clock (top right of Home) for **2 seconds**. Thirteen pages; **<** and **>** in the header
move between pages, the red **X** returns to Home (the screen timeout also returns to Home).
Values change with **−** / **+** (hold for auto-repeat). Every change is sent to the control task,
which checks and clamps it (same limits as the console), applies it at once and **saves it to
NVS 10 s after the last change**. Buttons marked † need a **second tap within 3 s** (the label
turns red: `CONFERMI?`). Long titles drop the page number; long button labels switch to the
regular font or wrap on two lines. If a change cannot be queued, the page shows
`Comando non arrivato: riprova`.

### 1 STATO — everything at a glance

<img src="img/ui/menu_1_stato.png" width="320">

| Line | Meaning |
|---|---|
| `T 19.60 FUSED stanza 19.55 CYD 19.64` | Control temperature and its source (FUSED / ROOM / BASE / NONE), room node, CYD sensor after correction |
| `sp u P I` + `cst` `eff` `fast` | Setpoint, PI demand u (0–1), P and I terms; `cst` = I frozen after a setpoint decrease; `eff`/`fast` = recovery running |
| `valvola APERTA (PULSE) prossima 102s` | Valve state, why (`PULSE`, `CONT`, `BOOST`, `ARRIVAL`, `LIMP`, `CLASSIC`, `USER_OFF`, `PLANT_OFF`, `FAULT`, `CYCLE_LIMIT`, `BOOT`, `TARGET`, `NO_DEMAND`), seconds to the next change |
| `blocco 0s oggi 34 min, 9 impulsi` | OFF_MIN lockout left; billed minutes and pulses today (reset at midnight and at reboot) |
| `allarmi 0x00` + `LIMP BOOST ARRIVO` | Alarm bits: 1 room lost, 2 CYD sensor lost, 4 no sensor, 8 disagreement, 16 time unknown, 32 open too long, 64 budget |
| `umid. rugiada algo` | Humidity, dew point, algorithm (PULSE or CLASSIC on A/B days) |
| `nodo stanza: 12 s fa, -61 dBm` | Room node: age of the last frame, signal strength (`nessun dato` if never heard) |
| `ora ... (RTC nodo / manuale)` | Clock and its source |
| `luce 37% (1830) rele off SD ok` | Room light, relay output, SD card |
| `fw acceso da reset` | Firmware version, uptime, reason of the last reset (power-on, PANIC, TASK-WDT, BROWNOUT…) |

### 2 DATA E ORA — manual time

<img src="img/ui/menu_2_ora.png" width="320">

The CYD has **no battery-backed clock**. The time comes from the room node's DS3231 (every 30 s)
or is set by hand here (later: from the phone). After a power cut the base gets the time back
from the node within 30 s; set it here only if the node is missing or its coin cell is flat.

1. The editor starts from the current time (or the firmware build date if unknown), hours selected.
2. **< CAMPO / CAMPO >** choose the field (giorno, mese, anno, ore, minuti; orange = selected).
3. **− / +** change it (hold to repeat). Day is limited to the month's length.
4. **IMPOSTA QUESTA ORA** sets the clock (local Italian time; summer/winter time is automatic).
   Manual time is the best source: the node's DS3231 is corrected from it within 30 s and the
   node no longer overrides it. `Ora impostata!` confirms.

Console equivalent: `time 2026-11-09 21:30`.

### 3 TEMPERATURE

<img src="img/ui/menu_3_temperature.png" width="320">

| Row | Parameter | Default | Range / step |
|---|---|---|---|
| Giorno (comfort) | `sp_comfort` | 20.0 °C | 5–25 / 0.5 |
| Notte | `sp_night` | 18.5 °C | 5–25 / 0.5 |
| Via / antigelo | `sp_away` | 7.0 °C | 5–12 / 0.5 (also used in SPENTO) |
| ARRIVO: durata forzata | `arrival_force_min` | 60 min | 0–240 / 15 (0 = ARRIVO only switches to AUTO) |
| Profilo riscaldamento | the three `recovery_*` | BILANCIATO | ECO / BILANCIATO / PRESTAZIONI ([04 §5.0](04-control-algorithm.md)) |

### 4 ORARIO — schedule (AUTO)

<img src="img/ui/menu_4_orario.png" width="320">

One rule for every day: **Giorno dalle** (Comfort starts) and **Notte dalle** (Night starts),
15-minute steps, plus **Preriscaldo mattino** (`preheat_min`, 60 min: Comfort's temperature is
used that long before "Giorno dalle", with efficient recovery). **APPLICA A TUTTI I GIORNI**
writes Monday–Sunday (highlighted, and `Modifiche NON salvate: premi APPLICA`, while there are
unsaved edits). After APPLICA the page shows `Salvo l'orario...` until the snapshot carries the new
week, then `Orario salvato per tutti i giorni`; if it does not arrive within 4 s:
`Orario NON salvato: riprova APPLICA` (the edits stay). Leaving the page (< > X) with unsaved
edits first shows `NON salvato: APPLICA, o tocca ancora per uscire`; a second tap within 3 s
leaves. If a per-day schedule was set from the console, the page says `Adesso: giorni diversi`
and APPLICA replaces it. Per-day editing: console `sched mon 07:00=C 23:00=N` (up to 4 slots per
day), later the web page.

<img src="img/ui/menu_4_orario_non_salvato.png" width="320">

### 5 SENSORI

<img src="img/ui/menu_5_sensori.png" width="320">

- Room node: temperature, humidity, age of the last frame (`nessun dato` if never heard), signal,
  fusion source.
- CYD sensor: raw, corrected, the correction, how many hours it has learned (`in uso` after 1 h of
  steady data with the screen off).
- **ACCOPPIA**: opens pairing for 60 s (button shows IN ASCOLTO); power or reset the node within
  that time. The first node paired becomes the room sensor (the next ones: bathroom).
- **IDENTIFICA**: the room sensor blinks its LED / OLED for 10 s, after its next report (≤ 30 s;
  the button shows IN ATTESA... until then).
- **DIMENTICA** †: forget all paired nodes (they must be paired again).
- **AZZERA CORR.** †: forget the learned CYD correction (after moving the box or the sensor).

### 6 SCHERMO

<img src="img/ui/menu_6_schermo.png" width="320">

| Row | Default | Range / step |
|---|---|---|
| Spegnimento schermo dopo | 30 s | 10–255 / 5 |
| Luminosita massima | 180 | 10–255 / 10 |
| Luminosita al buio (auto) | 12 | 1–max / 2 |
| LUMINOSITA AUTOMATICA | SI | toggle (NO = always the maximum) |

The last line shows the room light (%), the raw reading and the learned scale.

### 7 LED E RISPARMIO — status LED and power saving

<img src="img/ui/menu_7_led.png" width="320"> <img src="img/ui/menu_7_led_risparmio.png" width="320">

Two halves, switched with the **LED** / **RISPARMIO** buttons at the bottom (the lit one is shown).
Changes go to the control task as `SetLed` / `SetPower` requests (saved like every setting).

| Half | Row | Setting | Default | Range / step |
|---|---|---|---|---|
| LED | LED: ACCESO / SPENTO | `led.enabled` | on | toggle |
| LED | A RIPOSO: RESPIRA / BUIO | `led.idle` (slow blue breath when all is fine) | respira | toggle |
| LED | Luminosita LED | `led.bright` | 60 | 5–255 / 10 |
| LED | Battito: uno ogni | `led.period_ms` | 1.2 s | 0.4–10 s / 0.2 |
| LED | Durata del battito | `led.pulse_ms` (≤ period) | 0.40 s | 0.1 s–period / 0.05 |
| RISPARMIO | AL BUIO: 1/4 / PIENO | `led.night_dim` (LED at 1/4 in a dark room, LDR) | 1/4 | toggle |
| RISPARMIO | CPU LENTA: SI / NO | `eco_cpu` (80 MHz while the screen is off) | si | toggle |
| RISPARMIO | Potenza Wi-Fi | `wifi_tx_qdbm` | 11 dBm | 2–19.5 dBm / 1 |

The RISPARMIO half also shows the ESP32 chip temperature, the CPU clock and the LED state now
(`riposo`, `riscalda`, `finestra`, `avviso`, `guasto`, `spento`).

### 8 AVANZATE — every control parameter

<img src="img/ui/menu_8_avanzate.png" width="320"> <img src="img/ui/menu_8_avanzate_p2.png" width="320">

All 44 parameters, 4 per page (**< PREC / n-m/44 >** to scroll), grouped: temperatures, morning
and arrival, warm-up, valve, regulator, sensors, no-sensor emergency, warnings / humidity / method.
Each row shows an **Italian plain-words label** (`label` in `param_table.h`, also on the web page)
and the value in human units: durations in s / min / ore, duty fractions as %, choices as words
(`ECO`, `BILANCIATA`, `SI`, ...). The console (`get`/`set`), the web API and
[04 §7](04-control-algorithm.md#7-parameters-defaults) use the field names in the table below.
Out-of-range values are clamped. **Change these only if you know why**; `RIPRISTINO DI FABBRICA`
restores all.

| Parameter | Default | Range | Step | Meaning |
|---|---|---|---|---|
| `sp_comfort` / `sp_night` / `sp_away` | 20 / 18.5 / 7 °C | 5–25 (away ≤ 12) | 0.5 | Setpoints (also on TEMPERATURE) |
| `antifreeze_in_off` | 1 | 0/1 | — | SPENTO still keeps `sp_away` (antifreeze) |
| `preheat_min` | 60 min | 0–360 | 15 | Morning preheat in AUTO |
| `arrival_force_min` | 60 min | 0–240 | 15 | ARRIVO forced heating |
| `arrival_stop_c` | 2.0 °C | 0.5–10 | 0.5 | ARRIVO stops forcing within this of the setpoint |
| `recovery_schedule` / `recovery_user` / `recovery_arrival` | 2 bal | 0–2 | — | Warm-up style after a schedule rise / a manual change / arrival: 0 eco (pulses only), 1 performance, 2 balanced. Normally set together by the profile |
| `recovery_wide_c` | 1.5 °C | 0.5–5 | 0.5 | Balanced: "far from the setpoint" |
| `recovery_done_c` | 0.3 °C | 0.05–2 | 0.1 | Recovery ends this close to the setpoint |
| `on_min_s` | 180 s | 60–900 | 10 | Minimum ON = circuit fill time |
| `off_min_s` | 300 s | 180–3600 | 10 | Minimum OFF, absolute (valve protection) |
| `max_cycles_per_hour` | 8 | 2–12 | 1 | Wear guard |
| `kp` | 0.6 /°C | 0.05–3 | 0.05 | Proportional gain (duty per °C) |
| `ti_s` | 7200 s | 600–21600 | 600 | Integral time |
| `td_s` | 0 s | 0–1800 | 60 | Derivative time (off) |
| `tf_s` | 120 s | 0–900 | 10 | Measurement filter |
| `i_band_c` | 1.0 °C | 0.2–5 | 0.1 | Integrate only within this error |
| `i0` | 0.15 | 0–1 | 0.01 | Starting duty before anything is learned |
| `u_min` / `u_cont` | 0.03 / 0.90 | 0–0.2 / 0.5–1 | 0.01 | No pulses below / continuous above |
| `tick_s` | 30 s | 5–120 | 5 | PI period |
| `stale_s` | 300 s | 60–1800 | 30 | Room node considered lost |
| `w_room` | 0.7 | 0–1 | 0.05 | Weight of the room node in the fusion |
| `tau_offset_s` | 21600 s | 600–172800 | 1800 | CYD correction learning time constant |
| `offset_learn_max_slope_c_h` | 0.5 °C/h | 0.05–5 | 0.1 | Learn only while the room is this steady |
| `offset_min_learn_s` | 3600 s | 0–86400 | 600 | Learning before the CYD sensor joins the fusion |
| `disagree_c` / `disagree_s` | 1.5 °C / 600 s | 0.3–10 / 60–7200 | 0.1 / 60 | Sensor disagreement alarm |
| `median3` | 1 | 0/1 | — | Median-of-3 spike filter |
| `fail_policy` | 0 limp | 0/1 | — | No sensor at all: 0 = LIMP (pulses at learned duty), 1 = valve closed |
| `limp_min` / `limp_max` / `limp_default` | 0.05 / 0.30 / 0.15 | 0–0.6 | 0.01 | LIMP duty limits |
| `algo` | 0 pulse | 0–2 | — | 0 = pulse, 1 = classic ±hysteresis, 2 = alternate days (A/B test) |
| `classic_hyst_c` | 0.2 °C | 0.05–2 | 0.05 | Classic thermostat hysteresis |
| `cont_warn_s` | 14400 s | 600–86400 | 1800 | "Valve open too long" alarm |
| `budget_min_day` | 0 (off) | 0–1440 | 10 | Daily billed-minutes alarm |
| `room_offset_c` | 0 °C | −5–5 | 0.1 | Calibration added to the room node's temperature |
| `rh_low` / `rh_high` / `rh_hyst` | 35 / 60 / 3 % | 10–60 / low+5–95 / 0.5–10 | 1 / 1 / 0.5 | Humidity advice thresholds |

### 9 SIMULAZIONE

<img src="img/ui/menu_9_simulazione.png" width="320"> <img src="img/ui/menu_9_simulazione_attiva.png" width="320">

Bench test against a model room ([14](14-bench-test.md)). The relay works for real.

- −/+ sets the REAL offset: outdoor = real room + offset (default −20 K).
- **AVVIA REALE** / **AVVIA SINT.** start it. The synthetic outdoor is −2 °C ± 5 K, coldest at 03:00.
- While it runs:
  - the page shows the model (air, sensor, outdoor, radiators, power, valve, open minutes, heat, walls);
  - the two buttons switch the ambient;
  - **FERMA SIMULAZIONE** † stops it and restores the learned values.
- Home shows a purple "SIMULAZIONE fuori x C" line above any alarm:

<img src="img/ui/home_simulazione.png" width="320">

### 10 SISTEMA

<img src="img/ui/menu_10_sistema.png" width="320"> <img src="img/ui/menu_10_sistema_forzato.png" width="320">

- Firmware, uptime, last reset reason; SD state, log lines lost, free memory.
- ESP32 chip temperature (orange from 70 °C: heat in the 503 box), CPU clock, LED state; Wi-Fi
  power and whether the CPU slows down with the screen off.
- Room node: firmware, battery `87% (3.95 V)` (or `alimentato da rete`; orange with `SCARICA`
  when low), failed sensor reads in a row and in total, whether it has the DS3231 clock.
  `nessun dato` until its first report, `NON accoppiato` when no node is paired.
- **RISCALDA 1 ORA**: valve open for 60 min (respects the 5 min pause; Home shows `FORZATO 42'`).
  While a forced hour or ARRIVO runs the same button reads **FERMA (42')** / **FERMA ARRIVO**
  (teal) and ends it.
- **SPENTO (OFF)** †: heating off (antifreeze still active if `antifreeze_in_off`). Teal while
  off; AUTO on Home switches it back on.
- **SALVA ADESSO**: write settings and learned state to NVS now (normally automatic).
- **RIAVVIA** †: save and restart (valve closes, 5 min pause after boot).

<img src="img/ui/menu_10_sistema_conferma.png" width="320">

### 11 MANUTENZIONE — updates and resets

<img src="img/ui/menu_11_manutenzione.png" width="320"> <img src="img/ui/menu_11_manutenzione_sensore.png" width="320">

- First line: base and room-node firmware, how many half hours of the day profile are learned
  (`giornata tipo 30/48`); then the upload window state or the last action's result.
- **AGGIORNA BASE**: allow a firmware upload from the web page (192.168.4.1) for 10 minutes (the
  button shows `BASE: APERTO 7'`; tap again to close). Uploads are refused at any other time.
- **AGGIORNA SENSORE** †: the room node updates itself from the base: copy its image to the SD
  card as `/fw/<name>.bin` first (`node_sht4x.bin`, `node8266_sht31.bin`, `heltec8_dht22.bin`, ...:
  the PlatformIO environment name). The tap opens the same 10-minute window and sends `kCmdOta`;
  the node gets it with the ACK of its next report (≤ 30 s), joins the base's Wi-Fi and downloads
  the file. `Manca la scheda SD con il file` / `Nessun sensore accoppiato` otherwise.
- **AZZERA APPRESO** †: forget the learned duty and the CYD correction (`ResetLearning` 1+2).
- **AZZERA GIORNATA TIPO** †: forget the learned day profile used by LIMP (`ResetLearning` 4).
- **AZZERA TUTTO (FABBRICA)** †: factory reset: erase all settings and paired nodes, restart with
  defaults.

<img src="img/ui/menu_11_manutenzione_conferma.png" width="320">

### 12 RITORNO — planned return (base fw 0.11)

![planned return](img/ui/menu_12_ritorno.png)

Day and hour of the return; **VIA FINO A QUI** puts the house on VIA and stores the date. Heating starts 18 h
before (web page: 1–48 h) with pulses only, so the house is warm in time at the lowest cost. Works without internet
and survives power cuts; it needs a clock. Any choice made by hand while it is warming up ends it. If nobody
touches the thermostat for 24 h after the date, it goes back to VIA. Home shows "VIA fino a ven 9/1 ore 18:00".

### 13 RETE — remote access (base fw 0.11)

![network](img/ui/menu_13_rete_collegata.png)

On/off and what is going on. Names and passwords are entered on the web page (Impostazioni > Rete). Off by
default; the thermostat never needs it ([17](17-remote-access.md)).

### Planned screens (Phase 3)

| Screen | Content |
|---|---|
| Graph | 24 h / 6 h: control temperature, room node, CYD sensor (corrected), setpoint, valve bars |
| Stats | Today / yesterday / 7 days: billed minutes, pulses, mean temp, RMS error; season total vs last season |
| Schedule per day | Up to 4 slots/day, copy day → week (console `sched` already does it) |
| Planned return | "VIA fino al …": start heating before arriving (D23) |
| Wi-Fi | AP name/password/channel |

## Buzzer (GPIO 26, optional speaker)

Short beep on setpoint change (optional). Triple beep on alarms, repeated every 30 min, **only
between 08:00 and 21:00**, and it can be muted from the banner.

## Web page and JSON API (base v0.3, page reworked after bench run 1)

Connect a phone or PC to the base's Wi-Fi (`TermoMade-XXXX`, password from `secrets.h`) and open
**http://192.168.4.1**. No internet needed; the page has no external files. It is vanilla JS that
avoids `?.`, `??` and `.finally()` so old Android WebViews run it.

<img src="img/ui/web_home.png" width="200"> <img src="img/ui/web_window.png" width="200"> <img src="img/ui/web_settings.png" width="200">

**Top of the page (for the parents, kept simple):**
- Big room temperature (`(stima)` when it is an old held reading), `Umid. NN%`, setpoint −/+
  (clamped 5–25 °C, VIA 5–12 °C; the shown value stays on the new one while the change is in
  flight), mode buttons AUTO / GIORNO / NOTTE / VIA→ARRIVO, OFF (two taps: "Sicuro?"),
  Boost 60' / Stop, today's open minutes and pulses, graph.
- The **status line and the info line are the base's own texts** (`status_txt` / `info_txt`,
  built by `status_text.cpp`), identical to the touch screen. Info tone `alarm` → red banner,
  `sim` → purple banner, `advice` (humidity, steam, battery, SD) → blue line under the status,
  `action` (open-window pause) → banner with a **Riprendi il riscaldamento** button
  (`c=window_resume`).
- Without valid sensors (LIMP) −/+ choose the manual level OFF/10/20/30 %, up to `limp_max`.
- A grey banner says "Il termostato si sta avviando…" while the base answers 503; after two
  failed polls (5 s timeout each) a red one says the thermostat is not reachable and the cards
  are dimmed. A failed command shows a red toast with the reason.
- **The phone sets the clock**: when the base's time is unknown or more than 30 s off, the page
  sends the phone's time (best time source; the room node's RTC follows it).
- **Graph**: room temperature, setpoint and valve-open strip for 1 / 3 / 6 / 12 / 24 / 48 h
  (`GET /api/history?h=N`: `step_s`, `now`, arrays `t`, `sp` (null = no data / heating off) and
  `v` (valve open %), at most 240 points). Refreshed every minute.

**Impostazioni** (collapsed; every change answers with a toast carrying the base's message):
- Heating profile, day/night start for all days, screen timeout and brightness, save now.
- **LED di stato**: on/off, brightness, heartbeat period and pulse length (ms), slow breathing
  when idle, dimmer in the dark; shows what the LED is signalling now (`c=led`).
- **Risparmio energetico**: slow CPU while the screen is off, Wi-Fi transmit power 2–19.5 dBm
  (`c=power`); shows CPU MHz and the ESP32 die temperature.
- **Sensore stanza**: reading, age, signal, node firmware, battery % / V, read errors, RTC;
  pairing button (60 s); **Aggiorna sensore** (`c=node_ota`, enabled only inside the upload
  window): the room node updates itself from the node image previously uploaded to `/fw`
  (e.g. `heltec8_sht31.bin`).
- **File e aggiornamenti**: lists `/log`, `/fw`, `/www` on the SD card (newest first, tap to
  download); upload a file to `/fw` or `/www`; **Aggiorna termostato dalla scheda SD**
  (`c=fw_sd`, flashes `/fw/base_cyd.bin`); direct firmware upload (`/api/update`) kept. A
  `/www/index.html` on the card replaces this page (`/?builtin=1` forces the built-in one).
- **Azzera apprendimento**: forget the learned LIMP duty, the CYD sensor offset or the learned
  day profile (`c=reset_learning`, bits 1/2/4), each behind an in-page Sì/No box (the page does
  not rely on `confirm()`, which a WebView without a `WebChromeClient` suppresses).
- **Parametri avanzati**: every control parameter, Italian label first, then the field name and
  stored unit (as on the console). A change applies at once, is clamped and saved after 10 s.
- **Diagnostica**: the STATO page's values plus window, profile, CPU, Wi-Fi, LED state.

The satellite sensors have **no web page of their own**: they only talk to the base over
ESP-NOW, and everything about them is shown and set here or on the SENSORI page. Their sensor
type is fixed when the node firmware is built; the room reading can be corrected with
`room_offset_c` (±5 °C).

Protection: the Wi-Fi password only (no PIN yet). Anyone on that Wi-Fi can change settings,
but **uploads and firmware updates (base or node) are accepted only within 10 minutes of
MANUTENZIONE → AGGIORNA BASE** on the touch screen (or `ota` on the console): flashing needs someone at
the thermostat. The page greys those buttons out while the window is closed.

The page and the touch screen use the same request path into the control task, so the hard
rules (valve pauses, setpoint limits) hold whatever the page sends.

| Endpoint | Purpose |
|---|---|
| `GET /` | `/www/index.html` from the SD card if present, else the built-in page (`/?builtin=1` forces it) |
| `GET /api/status` | JSON: temperatures, setpoint, mode, valve, timers, alarms, clock, counters, node, schedule and screen settings, plus `status_txt`/`status_tone`, `info_txt`/`info_tone` (`normal dim accent alarm advice sim action`), `held`, `window`, `window_left_s`, `limp_profile`, `profile_slots` (0–48), `humidity` (0 unknown 1 ok 2 dry 3 humid 4 steam), `node_info` (null or `fw bat_mv bat_pct low_bat sensor_err err_streak err_total rtc`), `chip_c`, `cpu_mhz`, `led` (`en br per pul idle dim state`), `eco_cpu`, `tx_dbm`, `ota_left_s`. HTTP 503 `{"ok":false,"msg":"starting"}` while the base boots |
| `GET /api/params` | JSON list: `name`, `label`, `value`, `unit`, `step`, `kind` (1 = on/off or choice) |
| `GET /api/history?h=N` | Graph data (see above) |
| `GET /api/files?dir=/log` | `{"dir":"/log","files":[{"name":..,"size":..,"dir":false}]}` (dirs `/log`, `/fw`, `/www`) |
| `GET /api/file?path=/log/2026-12-05.csv` | Download one file |
| `POST /api/upload?dir=fw\|www` (multipart field `file`) | Save a file on the SD card (name `[A-Za-z0-9_.-]`); 403 outside the upload window |
| `POST /api/set` `name=&value=` | Change one parameter |
| `POST /api/update` (multipart field `fw`) | Firmware update of the base |
| `POST /api/cmd` `c=mode&v=0..4` · `c=sp&v=` · `c=adj&v=` · `c=boost&v=min` · `c=stop` · `c=arrive` · `c=limp&v=` · `c=profile&v=0..2` · `c=time&v=unix` · `c=sched&v=dayMin&v2=nightMin` · `c=screen&v=timeout&v2=max&v3=min&v4=auto` · `c=pair` · `c=save` · `c=window_resume` · `c=led` [`en br per pul idle dim`] · `c=power` [`eco tx`] · `c=node_ota` · `c=fw_sd` · `c=reset_learning&v=bits` · `c=return&v=unix&v2=leadHours` · `c=return_off` | Commands (form-encoded); reply `{"ok":bool,"msg":".."}` |

Try the page without hardware: `python tools/web_mock/mock_server.py [port] [--boot]` →
http://localhost:8080 (fake API with a little state, fake SD card in a temp folder; mock-only
commands `c=window`, `c=held`, `c=nosensor`, `c=ota`, `c=starting` to show those states).
`tools/web_mock/test_page.py [--shots docs/img/ui]` drives it in a browser (Playwright; uses
Chromium, or Edge/Chrome if Playwright's own browser is not installed) and is a step of
`tools/check.sh`. Not yet: per-day schedule, PIN.

Since base fw 0.11: `GET /api/net` (state, never a password) and `POST /api/net` with `a=on|off`,
`a=wifi&slot=0..2&ssid=&pass=`, `a=vps&text=` (the text of `thermostat.txt`), `a=host&host=&port=`. `/api/status` has
`ret_at`, `ret_on`, `ret_lead`, `net`. The server answers **only on the thermostat's own Wi-Fi**, never on the house's.
Console: `net`, `net on|off`, `net host <name> [port]`, `return <date> <time> [lead h]`, `return off`.

## Serial console (115200 baud, implemented in v0.1)

Type `help`. Every change goes through the same validated request path as the touch screen.

| Command | Effect |
|---|---|
| `status` (or `s`) | Everything: time, mode, temperatures, PI terms, valve, counters, alarms, link |
| `params`, `get <name>`, `set <name> <value>` | Read / change any parameter of [04 §7](04-control-algorithm.md) (clamped, saved after 10 s) |
| `mode auto\|comfort\|night\|away\|off` | Also Italian: `giorno`, `notte`, `via`, `spento` |
| `sp <degC>` | Setpoint (5–25 °C, as the +/− buttons) |
| `boost <min>\|off` | Boost 1–240 min. Never shortens the 5 min valve pause. `boost off` also ends ARRIVO's forced hour |
| `arrive` (or `arrivo`) | Same as the ARRIVO button |
| `limp auto\|<0..60>` | No valid temperature: manual heat level in % (0 = valve closed, capped at `limp_max`), `auto` = learned level |
| `time YYYY-MM-DD HH:MM[:SS]` | Set the clock (local time, Europe/Rome with DST). Best time source; the node RTC follows it |
| `sched`, `sched default`, `sched <all\|wk\|we\|mon..sun> HH:MM=C HH:MM=N ...` | Show / edit the weekly program (max 4 slots per day) |
| `pair`, `forget-nodes` | 60 s pairing window / forget all nodes |
| `node identify\|reboot\|forget` | Command for the room node, sent after its next report (forget also removes it from the base) |
| `ota [off]` | Allow a firmware upload from the web page for 10 minutes (or close it) |
| `touch on\|off`, `cal xmin xmax ymin ymax swap invx invy` | Raw touch dump, touch calibration |
| `screen <timeout_s> [max] [min] [auto 0/1]` | Screen timeout 10–255 s, max brightness 10–255, dark-room brightness, auto-brightness |
| `reset-learning duty\|offset\|all`, `save`, `reboot`, `factory YES` | Maintenance |
| `ls [dir]`, `cat <file> [offset]` | Read the SD card without taking it out (fw ≥ 0.9, read-only). `cat` prints hex lines with CRC, made for `tools/bench/pull_sd.py` |
